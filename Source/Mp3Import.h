#pragma once

#include "SliceAnalysis.h"

namespace chop
{
juce::String decodeMp3(const juce::File& file, AudioSource& source, int maxFrames);
}
