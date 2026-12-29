#!/usr/bin/env python3
"""Exercise the audio plug-in's input lifecycle with mocked device operations."""
import re
import subprocess
import tempfile
from pathlib import Path

source = (Path(__file__).resolve().parents[1] / 'userland/src/audio_plugin.c').read_text()


def function(name):
    start = re.search(r'static (?:Boolean|void|OSStatus)\n' + name + r'\(', source).start()
    brace = source.index('{', start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


code = r'''
#include <assert.h>
#include <errno.h>
#include <sys/types.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#define __unused __attribute__((unused))
typedef unsigned char Boolean;
typedef uint32_t UInt32, AudioObjectID;
typedef unsigned long long UInt64;
typedef int OSStatus;
typedef void *AudioServerPlugInDriverRef;
enum { OBJECT_CODEC=1, OBJECT_SPEAKER=2, kAudioHardwareBadObjectError=3,
 kAudioHardwareIllegalOperationError=4, kAudioObjectPropertyScopeInput=5,
 kAudioObjectPropertyScopeOutput=6 };
#define HAKIOS_AUDIO_RATE 48000
#define HAKIOS_AUDIO_DEVICE "/dev/hakios-audio"
struct device { UInt32 object, output, running; UInt64 anchor, periods; };
static struct device devices[2]={{.object=OBJECT_CODEC},{.object=OBJECT_SPEAKER,.output=7}};
static struct device *device_of(AudioObjectID id) {
 return id==OBJECT_CODEC?&devices[0]:id==OBJECT_SPEAKER?&devices[1]:0;
}
static int opens, closes, fail_open, mic=-1;
static UInt64 mic_frames, mic_heard, mic_short, written, refused;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static UInt64 mach_absolute_time(void) { return 100; }
static void say(const char *format, ...) {(void)format;}
static int fake_open(const char *path,int flags) {
 assert(!strcmp(path,"/dev/hakios-mic"));assert(flags==(O_RDONLY|O_NONBLOCK));
 opens++;if(fail_open){errno=ENXIO;return -1;}return 10;
}
static int fake_close(int fd) {assert(fd==10);closes++;return 0;}
static int fake_access(const char *path,int mode) {
 assert(!strcmp(path,"/dev/hakios-mic"));assert(mode==4);return fail_open?-1:0;
}
#define R_OK 4
static ssize_t fake_read(int fd, void *dst, size_t count) {
 const int16_t pcm[] = { -32768, 32767 };
 assert(fd==10 && count==8);
 memcpy(dst, pcm, sizeof pcm);
 return sizeof pcm;
}
#define read fake_read
#define open fake_open
#define close fake_close
#define access fake_access
'''
code += '\n'.join(function(n) for n in ('codec_open', 'codec_close', 'codec_read', 'start_io', 'stop_io'))
default_case = source.split('case kAudioDevicePropertyDeviceCanBeDefaultDevice:', 1)[1].split('break;', 1)[0]
code += '\nstatic int input_default(struct device *d, UInt32 scope) {\n#define WORD(value) return (value)\n' + default_case + '\n#undef WORD\n}\n'
code += r'''
int main(void) {
 fail_open=1;
 assert(start_io(0,OBJECT_CODEC,1)==kAudioHardwareIllegalOperationError);
 assert(devices[0].running==0 && mic==-1 && opens==1 && closes==0);
 assert(input_default(&devices[0],kAudioObjectPropertyScopeInput)==0);
 fail_open=0;
 assert(input_default(&devices[0],kAudioObjectPropertyScopeInput)==1);
 assert(input_default(&devices[1],kAudioObjectPropertyScopeInput)==0);
 assert(input_default(&devices[1],kAudioObjectPropertyScopeOutput)==1);
 assert(start_io(0,OBJECT_CODEC,1)==0 && devices[0].running==1 && opens==2);
 assert(start_io(0,OBJECT_CODEC,2)==0 && devices[0].running==2 && opens==2);
 int16_t samples[4]={1,1,1,1};
 codec_read(samples,4);
 assert(samples[0]==-32768 && samples[1]==32767 && !samples[2] && !samples[3]);
 assert(mic_frames==4 && mic_heard==2);
 assert(stop_io(0,OBJECT_CODEC,1)==0 && closes==0);
 assert(stop_io(0,OBJECT_CODEC,2)==0 && closes==1 && mic==-1);
 assert(stop_io(0,OBJECT_CODEC,2)==0 && closes==1);
 assert(start_io(0,999,1)==kAudioHardwareBadObjectError);
 assert(start_io(0,OBJECT_SPEAKER,1)==0 && opens==2);
 assert(stop_io(0,OBJECT_SPEAKER,1)==0);
}
'''
with tempfile.TemporaryDirectory(prefix='hakios-input-test-') as td:
    root = Path(td)
    (root / 'test.c').write_text(code)
    subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-pthread',
                    '-fsanitize=address,undefined', str(root / 'test.c'), '-o', str(root / 'test')], check=True)
    subprocess.run([str(root / 'test')], check=True)
print('PASS: input eligibility, failed-open rollback, synthetic PCM, short read, shared opens and final close; no microphone accessed.')
