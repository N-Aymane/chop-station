#include "SliceAnalysis.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace chop
{
namespace
{
float mono(const AudioSource& s, int i)
{
    return s.audio.getNumChannels() > 1 ? 0.5f * (s.audio.getSample(0, i) + s.audio.getSample(1, i)) : s.audio.getSample(0, i);
}
}

void analyse(AudioSource& source)
{
    const int length = source.audio.getNumSamples();
    if (length < 2) return;
    constexpr int peakCount = 4096;
    source.peaks.resize(peakCount);
    for (int i = 0; i < peakCount; ++i)
    {
        const int start = static_cast<int>(static_cast<int64_t>(i) * length / peakCount);
        const int end = juce::jlimit(start + 1, length, static_cast<int>(static_cast<int64_t>(i + 1) * length / peakCount));
        float peak = 0.0f;
        for (int j = start; j < end; ++j) peak = std::max(peak, std::abs(mono(source, j)));
        source.peaks[static_cast<size_t>(i)] = peak;
    }

    const int hop = std::max(1, static_cast<int>(source.sampleRate * 0.01));
    std::vector<float> envelope, onset;
    for (int start = 0; start < length; start += hop)
    {
        float energy = 0.0f;
        const int end = std::min(length, start + hop);
        for (int i = start; i < end; ++i) { const float x = mono(source, i); energy += x * x; }
        envelope.push_back(std::sqrt(energy / static_cast<float>(end - start)));
        const auto n = envelope.size();
        onset.push_back(n > 1 ? std::max(0.0f, envelope[n - 1] - envelope[n - 2]) : envelope.back());
    }
    const float maximum = *std::max_element(onset.begin(), onset.end());
    const float threshold = maximum * 0.08f;
    source.transients.clear();
    for (size_t i = 1; i + 1 < onset.size(); ++i)
        if (onset[i] >= threshold && onset[i] > onset[i - 1] && onset[i] >= onset[i + 1]
            && (source.transients.empty() || static_cast<int>(i) * hop - source.transients.back() > hop * 5))
            source.transients.push_back(static_cast<int>(i) * hop);
    source.downbeat = source.transients.empty() ? 0 : source.transients.front();

    float best = 0.0f;
    for (int tempo = 65; tempo <= 190; ++tempo)
    {
        const auto lag = static_cast<size_t>(std::lround(60.0 * source.sampleRate / (tempo * hop)));
        if (lag >= onset.size()) continue;
        float score = 0.0f;
        for (size_t i = lag; i < onset.size(); ++i) score += onset[i] * onset[i - lag];
        score /= static_cast<float>(onset.size() - lag);
        if (score > best) { best = score; source.bpm = tempo; }
    }

    // Chroma estimate from windowed spectral peaks; used as an informational key hint.
    constexpr int order = 12, fftSize = 1 << order;
    juce::dsp::FFT fft(order);
    std::array<float, 12> chroma{};
    std::vector<float> spectrum(2 * fftSize);
    const int stride = std::max(fftSize, length / 48);
    for (int start = 0; start + fftSize < length; start += stride)
    {
        std::fill(spectrum.begin(), spectrum.end(), 0.0f);
        for (int i = 0; i < fftSize; ++i)
            spectrum[static_cast<size_t>(i)] = mono(source, start + i) * (0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * static_cast<float>(i) / fftSize));
        fft.performFrequencyOnlyForwardTransform(spectrum.data());
        for (int bin = 2; bin < fftSize / 2 - 1; ++bin)
        {
            const double hz = bin * source.sampleRate / fftSize;
            if (hz < 65.0 || hz > 3000.0 || spectrum[bin] < spectrum[bin - 1] || spectrum[bin] < spectrum[bin + 1]) continue;
            const int note = static_cast<int>(std::lround(69 + 12 * std::log2(hz / 440.0)));
            chroma[static_cast<size_t>((note % 12 + 12) % 12)] += spectrum[bin];
        }
    }
    constexpr const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    float keyScore = 0.0f;
    for (int root = 0; root < 12; ++root)
        for (int minor = 0; minor <= 1; ++minor)
        {
            const float score = chroma[root] + 0.8f * chroma[(root + (minor ? 3 : 4)) % 12] + 0.9f * chroma[(root + 7) % 12];
            if (score > keyScore) { keyScore = score; source.key = juce::String(names[root]) + (minor ? " min" : " maj"); }
        }
}

int zeroCrossing(const AudioSource& source, int sample, int radius)
{
    const int length = source.audio.getNumSamples();
    if (sample <= 0 || sample >= length) return juce::jlimit(0, length, sample);
    for (int distance = 0; distance <= radius; ++distance)
        for (int sign : { -1, 1 })
        {
            const int i = sample + distance * sign;
            if (i <= 0 || i >= length) continue;
            const float a = mono(source, i - 1), b = mono(source, i);
            if ((a <= 0 && b >= 0) || (a >= 0 && b <= 0)) return i;
        }
    return sample;
}

namespace
{
double beatSamples(const AudioSource& source, double bpm)
{
    bpm = juce::jlimit(55.0, 210.0, bpm);
    if (bpm > 155.0) bpm *= 0.5;
    return source.sampleRate * 60.0 / bpm;
}

struct EnergyProfile
{
    explicit EnergyProfile(const AudioSource& source)
    {
        hop = std::max(1, static_cast<int>(source.sampleRate * 0.01));
        const int length = source.audio.getNumSamples();
        const int blocks = (length + hop - 1) / hop;
        rms.reserve(static_cast<size_t>(blocks));
        prefix.assign(static_cast<size_t>(blocks + 1), 0.0);
        for (int start = 0; start < length; start += hop)
        {
            const int end = std::min(length, start + hop);
            double energy = 0.0;
            for (int ch = 0; ch < source.audio.getNumChannels(); ++ch)
            {
                const auto* samples = source.audio.getReadPointer(ch);
                for (int i = start; i < end; ++i) energy += samples[i] * samples[i];
            }
            const float blockRms = static_cast<float>(std::sqrt(energy / ((end - start) * source.audio.getNumChannels())));
            rms.push_back(blockRms);
            peak = std::max(peak, blockRms);
            prefix[rms.size()] = prefix[rms.size() - 1] + blockRms;
        }
    }
    float average(int start, int end) const
    {
        const int first = juce::jlimit(0, static_cast<int>(rms.size()), start / hop);
        const int last = juce::jlimit(first, static_cast<int>(rms.size()), (end + hop - 1) / hop);
        return last > first ? static_cast<float>((prefix[static_cast<size_t>(last)] - prefix[static_cast<size_t>(first)]) / (last - first)) : 0.0f;
    }
    float at(int sample) const
    {
        return rms.empty() ? 0.0f : rms[static_cast<size_t>(juce::jlimit(0, static_cast<int>(rms.size()) - 1, sample / hop))];
    }
    int hop = 1;
    float peak = 0.0f;
    std::vector<float> rms;
    std::vector<double> prefix;
};

struct Candidate { SampleRange range; float score; int band = 0; };

int drumBand(const AudioSource& source, int start, int end)
{
    const auto* audio = source.audio.getReadPointer(0);
    float low = 0.0f, fast = 0.0f;
    double lowEnergy = 0, midEnergy = 0, highEnergy = 0;
    const float lowCoefficient = 1.0f - std::exp(-2.0f * juce::MathConstants<float>::pi * 160.0f / static_cast<float>(source.sampleRate));
    const float highCoefficient = 1.0f - std::exp(-2.0f * juce::MathConstants<float>::pi * 3500.0f / static_cast<float>(source.sampleRate));
    for (int i = start; i < end; ++i)
    {
        low += lowCoefficient * (audio[i] - low);
        fast += highCoefficient * (audio[i] - fast);
        const float mid = fast - low, high = audio[i] - fast;
        lowEnergy += low * low; midEnergy += mid * mid; highEnergy += high * high;
    }
    if (lowEnergy > midEnergy * 1.2 && lowEnergy > highEnergy) return 0;
    if (highEnergy > midEnergy * 0.65) return 2;
    return 1;
}
}

SampleRange findBeatWindow(const AudioSource& source, double bpm)
{
    const int length = source.audio.getNumSamples();
    if (length <= 1) return {};
    const double beat = beatSamples(source, bpm);
    const int window = std::min(length, static_cast<int>(beat * 64.0));
    if (window == length) return {0, length};
    const EnergyProfile energy(source);
    const int step = std::max(1, static_cast<int>(beat * 4.0));
    float best = -1.0f;
    int chosen = 0;
    for (int start = 0; start < length; start += step)
    {
        const int end = std::min(length, start + window);
        if (end - start < window) break;
        const float average = energy.average(start, end);
        const float head = energy.average(start, std::min(end, start + step));
        const float tail = energy.average(std::max(start, end - step), end);
        const auto first = std::lower_bound(source.transients.begin(), source.transients.end(), start);
        const auto last = std::lower_bound(first, source.transients.end(), end);
        const float density = static_cast<float>(std::distance(first, last)) / 64.0f;
        const float activity = std::min(1.0f, density / 3.0f);
        const float score = average * (0.65f + 0.35f * activity) + 0.2f * std::min(head, tail);
        if (score > best) { best = score; chosen = start; }
    }
    return {chosen, chosen + window};
}

std::vector<SampleRange> findBeatSamples(const AudioSource& source, int stem, double bpm, bool snap, int limit)
{
    const int length = source.audio.getNumSamples();
    if (length <= 1 || limit <= 0) return {};
    const EnergyProfile energy(source);
    if (energy.peak < 0.0015f) return {};
    const double beat = beatSamples(source, bpm);
    const bool drums = stem == 1;
    const float threshold = std::max(0.0015f, energy.peak * (drums ? 0.065f : 0.10f));
    const int minimum = std::max(2, static_cast<int>(source.sampleRate * (drums ? 0.045 : 0.20)));
    const int desired = static_cast<int>(beat * (drums ? 0.75 : stem == 2 ? 2.0 : stem == 3 ? 4.0 : 4.0));
    std::vector<int> starts = source.transients;
    if (!drums)
    {
        for (int i = 1; i < static_cast<int>(energy.rms.size()); ++i)
            if (energy.rms[static_cast<size_t>(i)] >= threshold && energy.rms[static_cast<size_t>(i - 1)] < threshold)
                starts.push_back(i * energy.hop);
        if (stem == 4 || stem == 2)
            for (double pos = std::max(0, source.downbeat); pos < length; pos += beat * 2.0)
                starts.push_back(static_cast<int>(pos));
    }
    if (energy.at(0) >= threshold) starts.push_back(0);
    std::sort(starts.begin(), starts.end());
    starts.erase(std::unique(starts.begin(), starts.end()), starts.end());
    std::vector<Candidate> candidates;
    for (const int onset : starts)
    {
        const int start = std::max(0, onset - energy.hop);
        int end = std::min(length, start + std::max(minimum, desired));
        if (drums)
        {
            const int next = [&] { const auto i = std::upper_bound(starts.begin(), starts.end(), onset + minimum); return i == starts.end() ? length : *i; }();
            end = std::min(end, next);
        }
        // Close one-shots and vocal phrases at a genuine quiet tail where possible.
        if (drums || stem == 3)
        {
            for (int point = start + minimum; point + energy.hop < end; point += energy.hop)
            {
                if (energy.at(point) < threshold * 0.5f && energy.at(point + energy.hop) < threshold * 0.5f)
                { end = point + energy.hop; break; }
            }
        }
        if (end - start < minimum) continue;
        const float attack = energy.average(start, std::min(end, start + energy.hop * 6));
        const float average = energy.average(start, end);
        if (attack < threshold && average < threshold) continue;
        if (average < threshold * 0.3f) continue;
        const float pre = energy.average(std::max(0, start - energy.hop * 4), start);
        const float edge = energy.average(std::max(start, end - energy.hop * 3), end);
        const float score = drums ? attack + 0.35f * average + 0.45f * std::max(0.0f, attack - pre)
                                  : average + 0.25f * attack - 0.12f * edge;
        const int band = drums ? drumBand(source, start, std::min(end, start + energy.hop * 12)) : 0;
        int actualStart = start, actualEnd = end;
        if (snap) { actualStart = zeroCrossing(source, start); actualEnd = zeroCrossing(source, end); }
        if (actualEnd > actualStart + minimum / 2) candidates.push_back({{actualStart, actualEnd}, score, band});
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
    std::vector<SampleRange> selected;
    auto take = [&](const Candidate& candidate)
    {
        if (static_cast<int>(selected.size()) >= limit) return;
        const auto& r = candidate.range;
        for (const auto& used : selected)
            if (r.start < used.end && used.start < r.end) return;
        selected.push_back(r);
    };
    if (drums)
        for (int band = 0; band < 3; ++band)
            for (const auto& c : candidates) if (c.band == band) { const auto size = selected.size(); take(c); if (selected.size() != size) break; }
    for (const auto& c : candidates) take(c);
    std::sort(selected.begin(), selected.end(), [](const SampleRange& a, const SampleRange& b) { return a.start < b.start; });
    return selected;
}

std::vector<int> chopPoints(const AudioSource& s, ChopMode mode, int count, double bpm, float sensitivity, bool snap)
{
    const int length = s.audio.getNumSamples();
    count = juce::jlimit(1, std::max(1, std::min(64, length)), count);
    std::vector<int> points { 0 };
    const double beat = s.sampleRate * 60.0 / juce::jlimit(30.0, 300.0, bpm);
    for (int i = 1; i < count; ++i)
    {
        const int target = static_cast<int>(static_cast<int64_t>(length) * i / count);
        int chosen = target;
        if (mode == ChopMode::smart)
        {
            const int radius = std::max(1, static_cast<int>(length / count * (0.1f + 0.35f * sensitivity)));
            int best = radius + 1;
            for (int onset : s.transients)
            {
                const int distance = std::abs(onset - target);
                if (distance < best && distance <= radius) { best = distance; chosen = onset; }
            }
            if (best > radius)
            {
                const double subdivision = beat / 4.0;
                const int grid = static_cast<int>(s.downbeat + std::round((target - s.downbeat) / subdivision) * subdivision);
                if (std::abs(grid - target) <= radius) chosen = grid;
            }
        }
        if (snap) chosen = zeroCrossing(s, chosen);
        points.push_back(juce::jlimit(points.back() + 1, length - (count - i), chosen));
    }
    points.push_back(length);
    return points;
}
}
