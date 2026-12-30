#pragma once

#include <JuceHeader.h>

namespace chop::studio
{
inline const auto chassis = juce::Colour(0xff0d0e11);
inline const auto well = juce::Colour(0xff14161a);
inline const auto raised = juce::Colour(0xff1e2128);
inline const auto edge = juce::Colour(0xff373a42);
inline const auto ink = juce::Colour(0xffdce0e5);
inline const auto secondary = juce::Colour(0xffa3a8b1);
inline const auto muted = juce::Colour(0xff747b86);
inline const auto amber = juce::Colour(0xffe89b4a);
inline const auto white = juce::Colour(0xfff7f8fa);
inline const std::array<juce::Colour, 5> stemColours {
    amber, juce::Colour(0xffe89b4a), juce::Colour(0xff3b82f6),
    juce::Colour(0xff10b981), juce::Colour(0xffef4444)
};

juce::Font font(float height, bool strong = false);
juce::Font mono(float height);
void surface(juce::Graphics&, juce::Rectangle<float>, juce::Colour, float radius = 6.0f, bool recessed = false);

class LookAndFeel final : public juce::LookAndFeel_V4
{
public:
    LookAndFeel();
    juce::Font getTextButtonFont(juce::TextButton&, int) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override;
    juce::Font getPopupMenuFont() override;
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool, bool) override;
    void drawButtonText(juce::Graphics&, juce::TextButton&, bool, bool) override;
    void drawComboBox(juce::Graphics&, int, int, bool, int, int, int, int, juce::ComboBox&) override;
    void positionComboBoxText(juce::ComboBox&, juce::Label&) override;
    juce::Label* createSliderTextBox(juce::Slider&) override;
    void drawLabel(juce::Graphics&, juce::Label&) override;
    int getSliderThumbRadius(juce::Slider&) override;
    void drawLinearSlider(juce::Graphics&, int, int, int, int, float, float, float, juce::Slider::SliderStyle, juce::Slider&) override;
    void drawRotarySlider(juce::Graphics&, int, int, int, int, float, float, float, juce::Slider&) override;
};
}
