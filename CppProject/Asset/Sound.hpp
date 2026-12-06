#pragma once
#include "Asset.hpp"

#include <QBuffer>
#include <QIODevice>
#include <atomic>
#include <memory>
#include <vector>

struct AVFrame;

namespace CppProject
{
	struct Sound : Asset
	{
		struct DecodedAudio
		{
			bool ok = false;
			bool cancelled = false;
			IntType samples = 0;
			std::shared_ptr<std::vector<int16_t>> pcmData;
			std::vector<RealType> maxSamples;
			std::vector<RealType> minSamples;
		};

		Sound(StringType filename);
		Sound(const std::shared_ptr<std::vector<int16_t>>& predecodedPcm, IntType sampleCount);
		~Sound();
		static bool HasAudioStream(StringType filename);
		static DecodedAudio DecodeFileToPcm(const QString& filename, std::atomic<bool>* cancelFlag = nullptr);

		QBuffer buffer;
		ALuint alBuffer = 0;
		IntType samples = 0;
		std::shared_ptr<std::vector<int16_t>> pcmData;
	};

	struct SoundInstance : Asset
	{
		SoundInstance(Sound* sound, BoolType loop);
		~SoundInstance();

		Sound* sound = nullptr;
		ALuint alSource = 0;
		BoolType paused = false;

		// Clean sounds that have finished playing.
		static void CleanSounds();

		static QVector<SoundInstance*> sounds;
	};
}
