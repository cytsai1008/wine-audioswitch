// wine-audioswitch: keeps Wine's CoreAudio output on the macOS default output device.
//
// winecoreaudio.so binds every AudioUnit to the device that was the default when the
// stream opened, and never moves it. This library patches the AudioUnit imports of
// winecoreaudio.so so that each output unit opens on the current default device and is
// moved to the new default whenever it changes. Capture units are left alone.
//
// It works whether it is loaded with DYLD_INSERT_LIBRARIES or with dlopen, because it
// rewrites the import slots (GOT) of winecoreaudio.so itself instead of relying on dyld
// interposing.
//
// Set WINE_AUDIOSWITCH_DEBUG=1 to log to stderr.

#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_UNITS 64

#define LOG(...)                                                                    \
  do {                                                                              \
    if (debug) {                                                                    \
      fprintf(stderr, "wine-audioswitch: " __VA_ARGS__);                            \
      fputc('\n', stderr);                                                          \
    }                                                                               \
  } while (0)

struct unit {
  AudioUnit au;  // NULL when the slot is free
  bool input;    // capture unit: never touched
  bool want_run; // what Wine last asked for: started or stopped
  bool busy;     // a move is in progress
};

static struct unit units[MAX_UNITS];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t idle = PTHREAD_COND_INITIALIZER;
static dispatch_queue_t queue;
static bool debug;

static const AudioObjectPropertyAddress default_output_address = {
    kAudioHardwarePropertyDefaultOutputDevice,
    kAudioObjectPropertyScopeGlobal,
    kAudioObjectPropertyElementMain,
};

static AudioObjectID default_output(void) {
  AudioObjectID dev = kAudioObjectUnknown;
  UInt32 size = sizeof dev;
  AudioObjectGetPropertyData(kAudioObjectSystemObject, &default_output_address, 0, NULL,
                             &size, &dev);
  return dev;
}

// Call with the lock held.
static struct unit *find(AudioUnit au) {
  for (int i = 0; i < MAX_UNITS; i++)
    if (units[i].au == au) return &units[i];
  return NULL;
}

// Call with the lock held.
static struct unit *find_or_add(AudioUnit au) {
  struct unit *u = find(au);
  if (u) return u;
  u = find(NULL);
  if (u) *u = (struct unit){.au = au};
  return u;
}

// Starts or stops the unit until its state matches what Wine wants, then clears busy.
// Wine's start and stop calls only record their wish while a move is in progress.
static void settle(struct unit *u, AudioUnit au) {
  bool running = false;
  for (;;) {
    pthread_mutex_lock(&lock);
    bool want = u->want_run;
    if (want == running) {
      u->busy = false;
      pthread_cond_broadcast(&idle);
      pthread_mutex_unlock(&lock);
      return;
    }
    pthread_mutex_unlock(&lock);
    if (want)
      AudioOutputUnitStart(au);
    else
      AudioOutputUnitStop(au);
    running = want;
  }
}

static void move_unit(int i, AudioObjectID dev) {
  pthread_mutex_lock(&lock);
  struct unit *u = &units[i];
  AudioUnit au = u->au;
  if (!au || u->input || u->busy) {
    pthread_mutex_unlock(&lock);
    return;
  }
  AudioObjectID cur = kAudioObjectUnknown;
  UInt32 size = sizeof cur;
  AudioUnitGetProperty(au, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global,
                       0, &cur, &size);
  if (cur == dev) {
    pthread_mutex_unlock(&lock);
    return;
  }
  // From here on a Dispose waits for us, and Start/Stop only record their wish.
  u->busy = true;
  pthread_mutex_unlock(&lock);

  AudioOutputUnitStop(au);
  AudioUnitUninitialize(au);
  OSStatus set = AudioUnitSetProperty(au, kAudioOutputUnitProperty_CurrentDevice,
                                      kAudioUnitScope_Global, 0, &dev, sizeof dev);
  OSStatus init = AudioUnitInitialize(au);
  LOG("unit %p moved from device %u to %u (set %d, init %d)", (void *)au, cur, dev,
      (int)set, (int)init);
  settle(u, au);
}

static void move_all(void) {
  AudioObjectID dev = default_output();
  if (dev == kAudioObjectUnknown) return;
  LOG("default output is now device %u", dev);
  for (int i = 0; i < MAX_UNITS; i++) move_unit(i, dev);
}

static void ensure_listener(void) {
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    queue = dispatch_queue_create("wine-audioswitch", DISPATCH_QUEUE_SERIAL);
    OSStatus err = AudioObjectAddPropertyListenerBlock(
        kAudioObjectSystemObject, &default_output_address, queue,
        ^(UInt32 count, const AudioObjectPropertyAddress *addresses) {
          (void)count;
          (void)addresses;
          move_all();
        });
    LOG("listening for default output changes (%d)", (int)err);
  });
}

// For tests: move every output unit to the current default now.
__attribute__((visibility("default"))) void wine_audioswitch_refresh(void) {
  ensure_listener();
  dispatch_sync(queue, ^{
    move_all();
  });
}

// ---- Hooks ------------------------------------------------------------------------

static OSStatus hook_set_property(AudioUnit au, AudioUnitPropertyID id,
                                  AudioUnitScope scope, AudioUnitElement element,
                                  const void *data, UInt32 size) {
  if (id == kAudioOutputUnitProperty_EnableIO && scope == kAudioUnitScope_Input &&
      element == 1 && data && size >= sizeof(UInt32)) {
    pthread_mutex_lock(&lock);
    struct unit *u = find_or_add(au);
    if (u && *(const UInt32 *)data) u->input = true;
    pthread_mutex_unlock(&lock);
  } else if (id == kAudioOutputUnitProperty_CurrentDevice &&
             scope == kAudioUnitScope_Global && data && size == sizeof(AudioObjectID)) {
    pthread_mutex_lock(&lock);
    struct unit *u = find_or_add(au);
    bool output = u && !u->input;
    pthread_mutex_unlock(&lock);
    if (output) {
      // Wine may ask for a default that it cached earlier: use the one in effect now.
      AudioObjectID dev = default_output();
      if (dev != kAudioObjectUnknown) {
        LOG("unit %p opens on device %u (Wine asked for %u)", (void *)au, dev,
            *(const AudioObjectID *)data);
        ensure_listener();
        return AudioUnitSetProperty(au, id, scope, element, &dev, sizeof dev);
      }
    }
  }
  return AudioUnitSetProperty(au, id, scope, element, data, size);
}

static OSStatus hook_start(AudioUnit au) {
  pthread_mutex_lock(&lock);
  struct unit *u = find(au);
  if (u) {
    u->want_run = true;
    if (u->busy) {
      pthread_mutex_unlock(&lock);
      return noErr;
    }
  }
  pthread_mutex_unlock(&lock);
  OSStatus err = AudioOutputUnitStart(au);
  if (err != noErr && u) {
    // A move began in between; it starts the unit when it is done.
    pthread_mutex_lock(&lock);
    if (find(au) == u && u->busy) err = noErr;
    pthread_mutex_unlock(&lock);
  }
  return err;
}

static OSStatus hook_stop(AudioUnit au) {
  pthread_mutex_lock(&lock);
  struct unit *u = find(au);
  if (u) {
    u->want_run = false;
    if (u->busy) {
      pthread_mutex_unlock(&lock);
      return noErr;
    }
  }
  pthread_mutex_unlock(&lock);
  return AudioOutputUnitStop(au);
}

static OSStatus hook_dispose(AudioComponentInstance au) {
  pthread_mutex_lock(&lock);
  struct unit *u = find(au);
  if (u) {
    u->want_run = false;
    while (u->busy) pthread_cond_wait(&idle, &lock);
    u->au = NULL;
  }
  pthread_mutex_unlock(&lock);
  return AudioComponentInstanceDispose(au);
}

// ---- Import patching -----------------------------------------------------------------

static struct {
  const char *name;
  void *replacement;
  void *original;
} hooks[] = {
    {"AudioUnitSetProperty", (void *)hook_set_property, NULL},
    {"AudioOutputUnitStart", (void *)hook_start, NULL},
    {"AudioOutputUnitStop", (void *)hook_stop, NULL},
    {"AudioComponentInstanceDispose", (void *)hook_dispose, NULL},
};
#define NHOOKS (sizeof hooks / sizeof hooks[0])

static void write_slot(void **slot, void *value) {
  vm_address_t page = (vm_address_t)slot & ~(vm_address_t)(vm_page_size - 1);
  vm_size_t len = (vm_address_t)(slot + 1) - page;
  if (vm_protect(mach_task_self(), page, len, false,
                 VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY) != KERN_SUCCESS) {
    LOG("cannot make import slot %p writable", (void *)slot);
    return;
  }
  *slot = value;
  // The import slots of a chained-fixups image live in __DATA_CONST, which is read-only.
  vm_protect(mach_task_self(), page, len, false, VM_PROT_READ);
}

static void patch_image(const struct mach_header_64 *mh, intptr_t slide) {
  int patched = 0;
  const struct load_command *lc = (const void *)(mh + 1);
  for (uint32_t c = 0; c < mh->ncmds; c++, lc = (const void *)((const char *)lc + lc->cmdsize)) {
    if (lc->cmd != LC_SEGMENT_64) continue;
    const struct segment_command_64 *seg = (const void *)lc;
    bool readonly = strcmp(seg->segname, "__DATA_CONST") == 0;
    const struct section_64 *sect = (const void *)(seg + 1);
    for (uint32_t s = 0; s < seg->nsects; s++, sect++) {
      uint32_t type = sect->flags & SECTION_TYPE;
      if (type != S_NON_LAZY_SYMBOL_POINTERS && type != S_LAZY_SYMBOL_POINTERS) continue;
      void **slots = (void **)(sect->addr + slide);
      for (uint64_t n = 0; n < sect->size / sizeof(void *); n++) {
        for (size_t h = 0; h < NHOOKS; h++) {
          if (!hooks[h].original || slots[n] != hooks[h].original) continue;
          if (readonly)
            write_slot(&slots[n], hooks[h].replacement);
          else
            slots[n] = hooks[h].replacement;
          patched++;
        }
      }
    }
  }
  LOG("patched %d imports of winecoreaudio.so", patched);
}

static void on_image(const struct mach_header *mh, intptr_t slide) {
  if (mh->magic != MH_MAGIC_64) return;
  Dl_info info;
  if (!dladdr(mh, &info) || !info.dli_fname) return;
  const char *base = strrchr(info.dli_fname, '/');
  base = base ? base + 1 : info.dli_fname;
  if (strcmp(base, "winecoreaudio.so") != 0) return;
  patch_image((const struct mach_header_64 *)mh, slide);
}

__attribute__((constructor)) static void init(void) {
  const char *d = getenv("WINE_AUDIOSWITCH_DEBUG");
  debug = d && *d && strcmp(d, "0") != 0;
  for (size_t h = 0; h < NHOOKS; h++) hooks[h].original = dlsym(RTLD_DEFAULT, hooks[h].name);
  // Called now for every image already loaded, and later for each new one.
  _dyld_register_func_for_add_image(on_image);
}
