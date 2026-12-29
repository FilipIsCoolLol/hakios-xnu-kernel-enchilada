// Public EAGL bridge for app executables. The compositor uses eagl.c.
#import <Foundation/Foundation.h>
#import <OpenGLES/EAGL.h>
#import <OpenGLES/EAGLDrawable.h>
#import <OpenGLES/ES3/gl.h>
#import <QuartzCore/CAEAGLLayer.h>
#import <objc/runtime.h>
#include <dlfcn.h>
#include <stdbool.h>
#include <math.h>
#include <pthread.h>

typedef void *OSMesaContext;
static OSMesaContext (*create_context)(const int *, OSMesaContext);
static GLboolean (*make_current)(OSMesaContext, void *, GLenum, GLsizei, GLsizei);
static void (*destroy_context)(OSMesaContext);
static pthread_once_t mesa_once = PTHREAD_ONCE_INIT;
static bool mesa_ready;

@interface HKGLESContext : NSObject
@property(nonatomic, assign) OSMesaContext mesa;
@property(nonatomic, strong) HKGLESContext *shared;
@property(nonatomic, strong) CAEAGLLayer *layer;
@property(nonatomic) GLuint renderbuffer;
@property(nonatomic) GLsizei width, height;
@property(nonatomic) EAGLRenderingAPI api;
@property(nonatomic, readonly) void *pixel;
@end
@implementation HKGLESContext {
    uint32_t _pixel;
}
- (void *)pixel { return &_pixel; }
- (void)dealloc { if (_mesa) destroy_context(_mesa); }
@end

// The thread dictionary holds the retained current context through thread exit.
static _Thread_local bool app_current;
static const char context_key;
static NSString *const current_key = @"org.hakios.eagl.current";
#define INTERPOSE(new, old) \
    __attribute__((used, section("__DATA,__interpose"))) \
    static const void *const interpose_##new[2] = {(const void *)new, (const void *)old}
#include "app_gles_gen.h"

static void *lookup(void *handle, const char *name)
{
    if (handle == RTLD_DEFAULT && name && name[0] == 'g' && name[1] == 'l') {
        void *proc = app_proc(name);
        if (proc) return proc;
    }
    return dlsym(handle, name);
}
INTERPOSE(lookup, dlsym);

static id (*native_init)(id, SEL, EAGLRenderingAPI, EAGLSharegroup *);
static BOOL (*native_set_current)(id, SEL, EAGLContext *);
static EAGLContext *(*native_current)(id, SEL);
static EAGLRenderingAPI (*native_api)(id, SEL);
static EAGLSharegroup *(*native_sharegroup)(id, SEL);
static BOOL (*native_storage)(id, SEL, NSUInteger, id);
static BOOL (*native_present)(id, SEL, NSUInteger);

static HKGLESContext *state(id context)
{
    return objc_getAssociatedObject(context, &context_key);
}

static void init_mesa(void)
{
    void *mesa = dlopen("/redwood/lib/libOSMesa.8.dylib", RTLD_LOCAL | RTLD_NOW | RTLD_FIRST);
    if (mesa && load_gl(mesa)) {
        create_context = dlsym(mesa, "OSMesaCreateContextAttribs");
        make_current = dlsym(mesa, "OSMesaMakeCurrent");
        destroy_context = dlsym(mesa, "OSMesaDestroyContext");
        mesa_ready = create_context && make_current && destroy_context;
    }
    fprintf(stderr, "hakios-app-gles: public EAGL Mesa backend %s in %s\n",
        mesa_ready ? "ready" : "unavailable", getprogname());
}

static id __attribute__((ns_returns_retained))
init_context(id __attribute__((ns_consumed)) self, SEL selector, EAGLRenderingAPI api, EAGLSharegroup *group)
{
    if (api != kEAGLRenderingAPIOpenGLES2 && api != kEAGLRenderingAPIOpenGLES3)
        return native_init(self, selector, api, group);
    pthread_once(&mesa_once, init_mesa);
    if (!mesa_ready)
        return native_init(self, selector, api, group);
    HKGLESContext *shared = state(group);
    if (group && (!shared || shared.api != api)) return nil;
    // OSMesa RGBA, depth 24, stencil 8, ES profile, requested major version.
    const int attributes[] = {0x22, GL_RGBA, 0x30, 24, 0x31, 8, 0x33, 0x38, 0x36, (int)api, 0};
    HKGLESContext *context = [HKGLESContext new];
    context.mesa = create_context(attributes, shared.mesa);
    if (!context.mesa) return nil;
    context.api = api;
    context.shared = shared;
    objc_setAssociatedObject(self, &context_key, context, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return self;
}

static id __attribute__((ns_returns_retained))
init_simple(id __attribute__((ns_consumed)) self, SEL selector, EAGLRenderingAPI api)
{
    (void)selector;
    return init_context(self, @selector(initWithAPI:sharegroup:), api, nil);
}

static BOOL set_current(id self, SEL selector, EAGLContext *object)
{
    HKGLESContext *context = state(object);
    NSMutableDictionary *thread = NSThread.currentThread.threadDictionary;
    if (context) {
        if (!make_current(context.mesa, context.pixel, GL_UNSIGNED_BYTE, 1, 1)) return NO;
        if (!app_current && native_current(self, @selector(currentContext)))
            native_set_current(self, selector, nil);
        thread[current_key] = object;
        app_current = true;
        return YES;
    }
    if (!native_set_current(self, selector, object)) return NO;
    if (app_current) make_current(NULL, NULL, 0, 0, 0);
    [thread removeObjectForKey:current_key];
    app_current = false;
    return YES;
}

static EAGLContext *current_context(id self, SEL selector)
{
    return app_current ? NSThread.currentThread.threadDictionary[current_key] : native_current(self, selector);
}
static EAGLRenderingAPI context_api(id self, SEL selector)
{
    HKGLESContext *context = state(self);
    return context ? context.api : native_api(self, selector);
}
static EAGLSharegroup *context_group(id self, SEL selector)
{
    HKGLESContext *context = state(self);
    if (!context) return native_sharegroup(self, selector);
    EAGLSharegroup *group = [EAGLSharegroup alloc];
    objc_setAssociatedObject(group, &context_key, context, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return group;
}

static BOOL drawable_storage(id self, SEL selector, NSUInteger target, CAEAGLLayer *layer)
{
    HKGLESContext *context = state(self);
    if (!context) return native_storage(self, selector, target, layer);
    if ([EAGLContext currentContext] != self || target != GL_RENDERBUFFER) return NO;
    GLint buffer = 0;
    mesa_glGetIntegerv(GL_RENDERBUFFER_BINDING, &buffer);
    if (!buffer) return NO;
    if (!layer) {
        mesa_glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 0, 0);
        context.renderbuffer = 0;
        context.layer = nil;
        return YES;
    }
    if (![layer isKindOfClass:CAEAGLLayer.class]) return NO;
    CGFloat width = ceil(layer.bounds.size.width * layer.contentsScale);
    CGFloat height = ceil(layer.bounds.size.height * layer.contentsScale);
    if (!(width > 0 && width <= 8192 && height > 0 && height <= 8192)) return NO;
    NSString *format = layer.drawableProperties[kEAGLDrawablePropertyColorFormat];
    GLenum storage = GL_RGBA8;
    if ([format isEqualToString:kEAGLColorFormatRGB565]) storage = GL_RGB565;
    else if ([format isEqualToString:kEAGLColorFormatSRGBA8]) storage = GL_SRGB8_ALPHA8;
    else if (format && ![format isEqualToString:kEAGLColorFormatRGBA8]) return NO;
    mesa_glRenderbufferStorage(GL_RENDERBUFFER, storage, (GLsizei)width, (GLsizei)height);
    GLint actual_width = 0, actual_height = 0;
    mesa_glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &actual_width);
    mesa_glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_HEIGHT, &actual_height);
    if (actual_width != (GLsizei)width || actual_height != (GLsizei)height) return NO;
    context.width = actual_width;
    context.height = actual_height;
    context.renderbuffer = (GLuint)buffer;
    context.layer = layer;
    return YES;
}

static BOOL present_buffer(id self, SEL selector, NSUInteger target)
{
    HKGLESContext *context = state(self);
    if (!context) return native_present(self, selector, target);
    if ([EAGLContext currentContext] != self || target != GL_RENDERBUFFER || !context.layer) return NO;
    GLint buffer = 0;
    mesa_glGetIntegerv(GL_RENDERBUFFER_BINDING, &buffer);
    if (!buffer || (GLuint)buffer != context.renderbuffer) return NO;
    const bool es3 = context.api == kEAGLRenderingAPIOpenGLES3;
    GLenum framebuffer = es3 ? GL_READ_FRAMEBUFFER : GL_FRAMEBUFFER;
    GLint old_fb = 0, alignment = 0, pack_buffer = 0, row_length = 0, skip_rows = 0, skip_pixels = 0;
    GLuint readback = 0;
    mesa_glGetIntegerv(es3 ? GL_READ_FRAMEBUFFER_BINDING : GL_FRAMEBUFFER_BINDING, &old_fb);
    mesa_glGetIntegerv(GL_PACK_ALIGNMENT, &alignment);
    mesa_glGenFramebuffers(1, &readback);
    if (!readback) return NO;
    mesa_glBindFramebuffer(framebuffer, readback);
    mesa_glFramebufferRenderbuffer(framebuffer, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, (GLuint)buffer);
    if (mesa_glCheckFramebufferStatus(framebuffer) != GL_FRAMEBUFFER_COMPLETE) {
        mesa_glBindFramebuffer(framebuffer, (GLuint)old_fb);
        mesa_glDeleteFramebuffers(1, &readback);
        return NO;
    }
    const size_t row = (size_t)context.width * 4, height = (size_t)context.height;
    NSMutableData *pixels = [NSMutableData dataWithLength:row * height];
    if (es3) {
        mesa_glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack_buffer);
        mesa_glGetIntegerv(GL_PACK_ROW_LENGTH, &row_length);
        mesa_glGetIntegerv(GL_PACK_SKIP_ROWS, &skip_rows);
        mesa_glGetIntegerv(GL_PACK_SKIP_PIXELS, &skip_pixels);
        mesa_glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        mesa_glPixelStorei(GL_PACK_ROW_LENGTH, 0);
        mesa_glPixelStorei(GL_PACK_SKIP_ROWS, 0);
        mesa_glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    }
    mesa_glPixelStorei(GL_PACK_ALIGNMENT, 1);
    mesa_glReadPixels(0, 0, context.width, context.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.mutableBytes);
    mesa_glPixelStorei(GL_PACK_ALIGNMENT, alignment);
    if (es3) {
        mesa_glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)pack_buffer);
        mesa_glPixelStorei(GL_PACK_ROW_LENGTH, row_length);
        mesa_glPixelStorei(GL_PACK_SKIP_ROWS, skip_rows);
        mesa_glPixelStorei(GL_PACK_SKIP_PIXELS, skip_pixels);
    }
    mesa_glBindFramebuffer(framebuffer, (GLuint)old_fb);
    mesa_glDeleteFramebuffers(1, &readback);
    // shortcut: CPU readback until a shared EAGL drawable can be handed to CoreAnimation.
    uint8_t *bytes = pixels.mutableBytes;
    for (size_t y = 0; y < height / 2; ++y) {
        uint8_t *top = bytes + y * row, *bottom = bytes + (height - 1 - y) * row;
        for (size_t x = 0; x < row; ++x) {
            uint8_t byte = top[x]; top[x] = bottom[x]; bottom[x] = byte;
        }
    }
    CGDataProviderRef provider = CGDataProviderCreateWithCFData((__bridge CFDataRef)pixels);
    CGColorSpaceRef colors = CGColorSpaceCreateDeviceRGB();
    CGImageRef image = provider && colors ? CGImageCreate(context.width, context.height, 8, 32, row,
        colors, kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big, provider, NULL, false,
        kCGRenderingIntentDefault) : NULL;
    if (image) {
        context.layer.contents = (__bridge id)image;
        CGImageRelease(image);
    }
    if (colors) CGColorSpaceRelease(colors);
    if (provider) CGDataProviderRelease(provider);
    return image != NULL;
}

__attribute__((constructor)) static void install(void)
{
    Class cls = EAGLContext.class;
    Method init = class_getInstanceMethod(cls, @selector(initWithAPI:sharegroup:));
    Method simple = class_getInstanceMethod(cls, @selector(initWithAPI:));
    Method storage = class_getInstanceMethod(cls, @selector(renderbufferStorage:fromDrawable:));
    Method present = class_getInstanceMethod(cls, @selector(presentRenderbuffer:));
    Method api = class_getInstanceMethod(cls, @selector(API));
    Method group = class_getInstanceMethod(cls, @selector(sharegroup));
    Method current = class_getClassMethod(cls, @selector(currentContext));
    Method set = class_getClassMethod(cls, @selector(setCurrentContext:));
    if (!init || !simple || !storage || !present || !api || !group || !current || !set) return;
    native_init = (typeof(native_init))method_setImplementation(init, (IMP)init_context);
    method_setImplementation(simple, (IMP)init_simple);
    native_storage = (typeof(native_storage))method_setImplementation(storage, (IMP)drawable_storage);
    native_present = (typeof(native_present))method_setImplementation(present, (IMP)present_buffer);
    native_api = (typeof(native_api))method_setImplementation(api, (IMP)context_api);
    native_sharegroup = (typeof(native_sharegroup))method_setImplementation(group, (IMP)context_group);
    native_current = (typeof(native_current))method_setImplementation(current, (IMP)current_context);
    native_set_current = (typeof(native_set_current))method_setImplementation(set, (IMP)set_current);
}
