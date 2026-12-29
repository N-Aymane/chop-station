#pragma once
#include "SliceAnalysis.h"
#include <functional>
#include <memory>

namespace chop
{
using StemSources = std::array<std::shared_ptr<const AudioSource>, 4>;
bool stemEngineAvailable();
juce::File defaultStemModel();
StemSources separateAudio(const AudioSource& source, const juce::File& model,
                          const std::function<bool(float)>& progress);
}
