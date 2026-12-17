/* Metal -> metal2vulkan -> Turnip: real shader draws into IOSurfaces at UI sizes.
 * Every texel and guards outside a buffer texture are checked; row padding is
 * reported separately (not application texels). No display takeover. */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <IOSurface/IOSurfaceRef.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <time.h>
#include <vector>
extern "C" id native_bridge_metal_open(const char *,const char *,uint64_t,void (*)(const char *,const char *));
extern "C" id native_bridge_metal_library_with_air(const void *,size_t);
extern "C" const void *nmb_fixture_air(size_t *);
extern "C" size_t native_bridge_metal_telemetry(char *,size_t);
static double ms(){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1000.0+t.tv_nsec/1e6;}
int main(int argc,char **argv){
 setvbuf(stdout,nullptr,_IONBF,0);
 const char *driver=argc>1?argv[1]:"/redwood/lib/libvulkan_freedreno.dylib";
 @autoreleasepool {
  id<MTLDevice> device=native_bridge_metal_open(driver,"/private/var/tmp/m2v-surface-test",0,nullptr);
  if(!device){puts("m2v_surface_draw_test: no device FAIL");return 2;}
  size_t airSize=0;const void *air=nmb_fixture_air(&airSize);
  id<MTLLibrary> lib=native_bridge_metal_library_with_air(air,airSize);
  MTLRenderPipelineDescriptor *desc=[MTLRenderPipelineDescriptor new];
  desc.vertexFunction=[lib newFunctionWithName:@"colored_vertex"];
  desc.fragmentFunction=[lib newFunctionWithName:@"colored_fragment"];
  desc.colorAttachments[0].pixelFormat=MTLPixelFormatBGRA8Unorm;
  NSError *error=nil;double t=ms();
  id<MTLRenderPipelineState> pipe=[device newRenderPipelineStateWithDescriptor:desc error:&error];
  if(!pipe){printf("m2v_surface_draw_test: pipeline FAIL %s\n",error.localizedDescription.UTF8String);return 2;}
  printf("m2v_surface_draw_test: shader pipeline %.3f ms\n",ms()-t);
  id<MTLCommandQueue> queue=[device newCommandQueue];if(!queue)return 2;
  const unsigned sizes[][2]={{256,256},{1125,2436},{1080,2280}};
  unsigned failures=0;
  for(const auto &size:sizes){
   unsigned width=size[0],height=size[1];
   NSDictionary *props=@{(id)kIOSurfaceWidth:@(width),(id)kIOSurfaceHeight:@(height),(id)kIOSurfaceBytesPerElement:@4,(id)kIOSurfacePixelFormat:@((uint32_t)'BGRA')};
   IOSurfaceRef surface=IOSurfaceCreate((__bridge CFDictionaryRef)props);
   if(!surface){puts("m2v_surface_draw_test: surface FAIL");return 2;}
   size_t row=IOSurfaceGetBytesPerRow(surface),alloc=IOSurfaceGetAllocSize(surface);
   IOSurfaceLock(surface,0,nullptr);memset(IOSurfaceGetBaseAddress(surface),0xa5,alloc);IOSurfaceUnlock(surface,0,nullptr);
   MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:width height:height mipmapped:NO];
   td.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;td.storageMode=MTLStorageModeShared;
   id<MTLTexture> tex=[device newTextureWithDescriptor:td iosurface:surface plane:0];
   if(!tex){puts("m2v_surface_draw_test: texture FAIL");CFRelease(surface);return 2;}
   const float pos[6][2]={{-1,1},{0,1},{-1,0},{0,1},{0,0},{-1,0}};
   float colors[6][4];for(auto &c:colors){c[0]=1;c[1]=0.2f;c[2]=0;c[3]=1;}
   double sum=0,best=1e9;unsigned completedFrames=0;
   for(unsigned frame=0;frame<20;frame++){
    id<MTLCommandBuffer> cb=[queue commandBuffer];
    MTLRenderPassDescriptor *pass=[MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture=tex;pass.colorAttachments[0].loadAction=MTLLoadActionClear;
    pass.colorAttachments[0].storeAction=MTLStoreActionStore;pass.colorAttachments[0].clearColor=MTLClearColorMake(0,0,1,1);
    id<MTLRenderCommandEncoder> e=[cb renderCommandEncoderWithDescriptor:pass];if(!e)return 2;
    [e setRenderPipelineState:pipe];[e setVertexBytes:pos length:sizeof(pos) atIndex:0];[e setVertexBytes:colors length:sizeof(colors) atIndex:1];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6];[e endEncoding];
    t=ms();[cb commit];[cb waitUntilCompleted];double took=ms()-t;completedFrames++;sum+=took;if(took<best)best=took;
    if(cb.status!=MTLCommandBufferStatusCompleted){printf("m2v_surface_draw_test: command FAIL %s\n",cb.error.localizedDescription.UTF8String);return 1;}
    IOSurfaceLock(surface,kIOSurfaceLockReadOnly,nullptr);
    const uint8_t *base=(const uint8_t *)IOSurfaceGetBaseAddress(surface);unsigned bad=0,padding=0;
    for(unsigned y=0;y<height;y++){
     for(unsigned x=0;x<width;x++){
      uint32_t got;memcpy(&got,base+y*row+x*4,4);
      uint32_t expected=x<width/2 && y<height/2?0xffff3300u:0xff0000ffu;
      if(got!=expected)bad++;
     }
     for(size_t x=width*4;x<row;x++)if(base[y*row+x]!=0xa5)padding++;
    }
    IOSurfaceUnlock(surface,kIOSurfaceLockReadOnly,nullptr);
    if(padding && frame==0)printf("m2v_surface_draw_test: %ux%u unused row-padding bytes changed=%u (not texels)\n",width,height,padding);
    if(bad){printf("m2v_surface_draw_test: %ux%u frame %u bad=%u padding_changed=%u FAIL\n",width,height,frame,bad,padding);failures++;break;}
   }
   printf("m2v_surface_draw_test: %ux%u row=%zu: %u shader draws mean=%.3f ms best=%.3f ms\n",width,height,row,completedFrames,completedFrames?sum/completedFrames:0,best);
   tex=nil;CFRelease(surface);
  }
  /* A texture over an offset in a larger no-copy buffer. Unlike unused row
   * padding, bytes outside the image's page-rounded allocation are guards. */
  {
   const size_t width=1125,height=2436,row=4544,guard=16384;
   const size_t span=(row*((height+3)&~size_t(3))+guard-1)&~(guard-1),total=span+2*guard;
   void *pages=nullptr;if(posix_memalign(&pages,guard,total))return 2;memset(pages,0xa5,total);
   id<MTLBuffer> buffer=[device newBufferWithBytesNoCopy:pages length:total options:MTLResourceStorageModeShared deallocator:nil];
   MTLTextureDescriptor *td=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:width height:height mipmapped:NO];
   td.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;td.storageMode=MTLStorageModeShared;
   id<MTLTexture> tex=[buffer newTextureWithDescriptor:td offset:guard bytesPerRow:row];if(!tex)return 2;
   MTLRenderPassDescriptor *pass=[MTLRenderPassDescriptor renderPassDescriptor];pass.colorAttachments[0].texture=tex;
   pass.colorAttachments[0].loadAction=MTLLoadActionClear;pass.colorAttachments[0].storeAction=MTLStoreActionStore;
   pass.colorAttachments[0].clearColor=MTLClearColorMake(0,0,1,1);
   id<MTLCommandBuffer> cb=[queue commandBuffer];[[cb renderCommandEncoderWithDescriptor:pass] endEncoding];[cb commit];[cb waitUntilCompleted];
   if(cb.status!=MTLCommandBufferStatusCompleted)return 1;
   const uint8_t *base=(const uint8_t *)pages;unsigned bad=0,guards=0;
   for(size_t y=0;y<height;y++)for(size_t x=0;x<width;x++){uint32_t pixel;memcpy(&pixel,base+guard+y*row+x*4,4);if(pixel!=0xff0000ffu)bad++;}
   for(size_t x=0;x<guard;x++)if(base[x]!=0xa5 || base[guard+span+x]!=0xa5)guards++;
   printf("m2v_surface_draw_test: offset no-copy texture: bad=%u outside-allocation guards changed=%u %s\n",bad,guards,bad||guards?"FAIL":"PASS");
   if(bad||guards)failures++;
   /* The process reclaims these test pages after all objects and GPU imports
    * are released; do not free them while an autoreleased texture can own them. */
  }
  char stats[8192]={};native_bridge_metal_telemetry(stats,sizeof(stats));stats[sizeof(stats)-1]=0;printf("%s",stats);
  printf("m2v_surface_draw_test: %s\n",failures?"FAIL":"PASS");return failures?1:0;
 }
}
