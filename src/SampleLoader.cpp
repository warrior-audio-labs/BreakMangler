#include "Sample.hpp"
#include <algorithm>
#include <cstdio>

#if defined(__APPLE__)
#include <AudioToolbox/AudioToolbox.h>
#include <CoreFoundation/CoreFoundation.h>
#else
// Non-macOS fallback decoder (Windows/Linux builds): dr_wav, vendored in
// src/dr_wav.h (public domain / MIT-0, same copy as Sample Jockey).
#define DR_WAV_IMPLEMENTATION
#include "dr_wav.h"
#endif

static const long long kMaxFrames64 = 192000LL * 60 * 10;

std::shared_ptr<SampleBuffer> SampleBuffer::load(const std::string& path) {
	auto buf = std::make_shared<SampleBuffer>();
	buf->path = path;
	size_t slash = path.find_last_of("/\\");
	buf->name = (slash == std::string::npos) ? path : path.substr(slash + 1);

#if defined(__APPLE__)
	CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8*)path.c_str(), (CFIndex)path.size(), false);
	if (!url) {
		return buf;
	}
	ExtAudioFileRef af = nullptr;
	OSStatus err = ExtAudioFileOpenURL(url, &af);
	CFRelease(url);
	if (err != noErr || !af) {
		return buf;
	}

	AudioStreamBasicDescription fileFormat{};
	UInt32 propSize = sizeof(fileFormat);
	err = ExtAudioFileGetProperty(af, kExtAudioFileProperty_FileDataFormat, &propSize, &fileFormat);
	if (err != noErr) { ExtAudioFileDispose(af); return buf; }

	int channels = (fileFormat.mChannelsPerFrame >= 2) ? 2 : 1;
	AudioStreamBasicDescription clientFormat{};
	clientFormat.mSampleRate = fileFormat.mSampleRate;
	clientFormat.mFormatID = kAudioFormatLinearPCM;
	clientFormat.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
	clientFormat.mBitsPerChannel = 32;
	clientFormat.mChannelsPerFrame = channels;
	clientFormat.mFramesPerPacket = 1;
	clientFormat.mBytesPerFrame = 4 * channels;
	clientFormat.mBytesPerPacket = 4 * channels;
	err = ExtAudioFileSetProperty(af, kExtAudioFileProperty_ClientDataFormat, sizeof(clientFormat), &clientFormat);
	if (err != noErr) { ExtAudioFileDispose(af); return buf; }

	SInt64 frameCount = 0;
	propSize = sizeof(frameCount);
	err = ExtAudioFileGetProperty(af, kExtAudioFileProperty_FileLengthFrames, &propSize, &frameCount);
	if (err != noErr || frameCount <= 0) { ExtAudioFileDispose(af); return buf; }
	if (frameCount > kMaxFrames64) frameCount = kMaxFrames64;

	buf->left.assign((size_t)frameCount, 0.f);
	buf->right.assign((size_t)frameCount, 0.f);
	buf->stereo = (channels == 2);
	buf->sampleRate = (int)std::round(fileFormat.mSampleRate);
	if (buf->sampleRate <= 0) buf->sampleRate = 44100;

	const UInt32 chunk = 4096;
	std::vector<float> interleaved;
	interleaved.resize(chunk * channels);
	UInt64 framesReadTotal = 0;
	while (framesReadTotal < (UInt64)frameCount) {
		UInt32 framesToRead = (UInt32)std::min<UInt64>(chunk, (UInt64)frameCount - framesReadTotal);
		AudioBufferList abl{};
		abl.mNumberBuffers = 1;
		abl.mBuffers[0].mNumberChannels = channels;
		abl.mBuffers[0].mDataByteSize = framesToRead * sizeof(float) * channels;
		abl.mBuffers[0].mData = interleaved.data();
		err = ExtAudioFileRead(af, &framesToRead, &abl);
		if (err != noErr || framesToRead == 0) break;
		for (UInt32 i = 0; i < framesToRead; i++) {
			buf->left[(size_t)framesReadTotal + i] = interleaved[i * channels + 0];
			buf->right[(size_t)framesReadTotal + i] = (channels == 2) ? interleaved[i * channels + 1] : interleaved[i * channels + 0];
		}
		framesReadTotal += framesToRead;
	}
	buf->left.resize((size_t)framesReadTotal);
	buf->right.resize((size_t)framesReadTotal);
	ExtAudioFileDispose(af);
#else
	// Windows/Linux: decode WAV with dr_wav (any WAV encoding dr_wav
	// supports, converted to float; first two channels kept).
	drwav wav;
	if (!drwav_init_file(&wav, path.c_str(), nullptr)) {
		return buf;
	}
	int channels = wav.channels >= 2 ? 2 : (int) wav.channels;
	drwav_uint64 total = wav.totalPCMFrameCount;
	if (channels <= 0 || total == 0) {
		drwav_uninit(&wav);
		return buf;
	}
	if (total > (drwav_uint64) kMaxFrames64) total = (drwav_uint64) kMaxFrames64;
	std::vector<float> interleaved((size_t) total * (size_t) wav.channels);
	drwav_uint64 framesRead = drwav_read_pcm_frames_f32(&wav, total, interleaved.data());
	buf->sampleRate = (int) wav.sampleRate;
	if (buf->sampleRate <= 0) buf->sampleRate = 44100;
	buf->stereo = (channels == 2);
	buf->left.resize((size_t) framesRead);
	buf->right.resize((size_t) framesRead);
	int srcChannels = (int) wav.channels;
	for (drwav_uint64 i = 0; i < framesRead; i++) {
		buf->left[(size_t) i] = interleaved[(size_t) i * srcChannels + 0];
		buf->right[(size_t) i] = (channels == 2) ? interleaved[(size_t) i * srcChannels + 1] : interleaved[(size_t) i * srcChannels + 0];
	}
	drwav_uninit(&wav);
#endif
	return buf;
}
