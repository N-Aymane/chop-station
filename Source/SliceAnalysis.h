#pragma once
#include <JuceHeader.h>
#include <array>
#include <vector>

namespace chop
{
struct AudioSource
{
    juce::AudioBuffer<float> audio;
    double sampleRate = 44100.0;
    juce::String name;
    double bpm = 120.0;
    int downbeat = 0;
    juce::String key = "--";
    std::vector<float> peaks;
    std::vector<int> transients;
};

enum class ChopMode { smart, grid, manual };
void analyse(AudioSource& source);
int zeroCrossing(const AudioSource& source, int sample, int radius = 256);
std::vector<int> chopPoints(const AudioSource& source, ChopMode mode, int count, double bpm,
                            float sensitivity, bool snap);
}
