// Opens AudioUnits the way winecoreaudio.so does, through its own imports.
#include <AudioToolbox/AudioToolbox.h>
#include <stdio.h>
#include <string.h>

static OSStatus silence(void *ref, AudioUnitRenderActionFlags *flags,
                        const AudioTimeStamp *ts, UInt32 bus, UInt32 frames,
                        AudioBufferList *data) {
  (void)ref;
  (void)ts;
  (void)bus;
  (void)frames;
  *flags |= kAudioUnitRenderAction_OutputIsSilence;
  for (UInt32 i = 0; i < data->mNumberBuffers; i++)
    memset(data->mBuffers[i].mData, 0, data->mBuffers[i].mDataByteSize);
  return noErr;
}

AudioUnit fake_open(AudioObjectID dev, int capture) {
  AudioComponentDescription desc = {kAudioUnitType_Output, kAudioUnitSubType_HALOutput,
                                    kAudioUnitManufacturer_Apple, 0, 0};
  AudioUnit au;
  if (AudioComponentInstanceNew(AudioComponentFindNext(NULL, &desc), &au)) return NULL;
  if (capture) {
    UInt32 on = 1, off = 0;
    AudioUnitSetProperty(au, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Input, 1,
                         &on, sizeof on);
    AudioUnitSetProperty(au, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Output, 0,
                         &off, sizeof off);
  }
  OSStatus err = AudioUnitSetProperty(au, kAudioOutputUnitProperty_CurrentDevice,
                                      kAudioUnitScope_Global, 0, &dev, sizeof dev);
  if (err) fprintf(stderr, "fakewine: set device %u failed: %d\n", dev, (int)err);
  if (!capture) {
    AudioStreamBasicDescription fmt = {48000, kAudioFormatLinearPCM,
                                       kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked,
                                       8, 1, 8, 2, 32, 0};
    AudioUnitSetProperty(au, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0,
                         &fmt, sizeof fmt);
    AURenderCallbackStruct cb = {silence, NULL};
    AudioUnitSetProperty(au, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0,
                         &cb, sizeof cb);
  }
  AudioUnitInitialize(au);
  if (!capture) AudioOutputUnitStart(au);
  return au;
}

void fake_close(AudioUnit au) {
  AudioOutputUnitStop(au);
  AudioComponentInstanceDispose(au);
}
