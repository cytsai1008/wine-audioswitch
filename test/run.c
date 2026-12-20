// Loads the plugin the way npload.so does (dlopen), then the fake Wine, and checks that
// output units follow the default device while capture units stay where they were put.
#include <AudioToolbox/AudioToolbox.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

static AudioObjectID default_dev(AudioObjectPropertySelector sel) {
  AudioObjectPropertyAddress a = {sel, kAudioObjectPropertyScopeGlobal,
                                  kAudioObjectPropertyElementMain};
  AudioObjectID d = 0;
  UInt32 s = sizeof d;
  AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, NULL, &s, &d);
  return d;
}

// Any output device other than the given one.
static AudioObjectID other_output(AudioObjectID not) {
  AudioObjectPropertyAddress a = {kAudioHardwarePropertyDevices,
                                  kAudioObjectPropertyScopeGlobal,
                                  kAudioObjectPropertyElementMain};
  UInt32 s = 0;
  AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &a, 0, NULL, &s);
  AudioObjectID *ids = malloc(s);
  AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, NULL, &s, ids);
  AudioObjectID found = 0;
  for (UInt32 i = 0; i < s / sizeof *ids && !found; i++) {
    AudioObjectPropertyAddress c = {kAudioDevicePropertyStreams,
                                    kAudioObjectPropertyScopeOutput,
                                    kAudioObjectPropertyElementMain};
    UInt32 n = 0;
    AudioObjectGetPropertyDataSize(ids[i], &c, 0, NULL, &n);
    if (n && ids[i] != not) found = ids[i];
  }
  free(ids);
  return found;
}

static AudioObjectID unit_dev(AudioUnit au) {
  AudioObjectID d = 0;
  UInt32 s = sizeof d;
  AudioUnitGetProperty(au, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global,
                       0, &d, &s);
  return d;
}

static int running(AudioUnit au) {
  UInt32 r = 0, s = sizeof r;
  AudioUnitGetProperty(au, kAudioOutputUnitProperty_IsRunning, kAudioUnitScope_Global, 0,
                       &r, &s);
  return r != 0;
}

static int fails;
#define CHECK(cond, what)                                                               \
  do {                                                                                  \
    int ok = (cond);                                                                    \
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);                                     \
    fails += !ok;                                                                       \
  } while (0)

int main(int argc, char **argv) {
  if (argc != 3) return 2;
  void *plugin = dlopen(argv[1], RTLD_NOW);
  if (!plugin) {
    fprintf(stderr, "%s\n", dlerror());
    return 1;
  }
  void *wine = dlopen(argv[2], RTLD_NOW);
  if (!wine) {
    fprintf(stderr, "%s\n", dlerror());
    return 1;
  }
  AudioUnit (*fake_open)(AudioObjectID, int) = dlsym(wine, "fake_open");
  void (*fake_close)(AudioUnit) = dlsym(wine, "fake_close");
  void (*refresh)(void) = dlsym(plugin, "wine_audioswitch_refresh");
  if (!fake_open || !fake_close) {
    // A real winecoreaudio.so: the patch log above is the whole check.
    printf("loaded %s, no test helpers in it\n", argv[2]);
    return 0;
  }

  AudioObjectID def = default_dev(kAudioHardwarePropertyDefaultOutputDevice);
  AudioObjectID other = other_output(def);
  printf("default output %u, other output %u\n", def, other);
  if (!other) {
    printf("need a second output device to test moving\n");
    return 1;
  }

  AudioUnit out = fake_open(other, 0);
  CHECK(unit_dev(out) == def, "output unit opens on the default device, not the one Wine named");
  CHECK(running(out), "output unit is running");

  // Push it away behind the plugin's back (the real function, not Wine's import).
  AudioUnitSetProperty(out, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0,
                       &other, sizeof other);
  CHECK(unit_dev(out) == other, "output unit was pushed to the other device");
  refresh();
  CHECK(unit_dev(out) == def, "refresh moves it back to the default device");
  CHECK(running(out), "output unit is running again after the move");

  AudioObjectID in_def = default_dev(kAudioHardwarePropertyDefaultInputDevice);
  if (in_def) {
    AudioUnit in = fake_open(in_def, 1);
    refresh();
    CHECK(unit_dev(in) == in_def, "capture unit is left on its device");
    fake_close(in);
  }

  fake_close(out);
  refresh();
  printf("%s\n", fails ? "FAILED" : "all passed");
  return fails != 0;
}
