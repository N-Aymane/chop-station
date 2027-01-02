#include "StudioTheme.h"
#include "StudioFonts.h"
#include <cmath>

namespace chop::studio
{
namespace
{
juce::Typeface::Ptr regularFace()
{
    static const auto face = juce::Typeface::createSystemTypefaceFor(StudioFonts::inter_regular_ttf, StudioFonts::inter_regular_ttfSize);
    return face;
}
juce::Typeface::Ptr strongFace()
{
    static const auto face = juce::Typeface::createSystemTypefaceFor(StudioFonts::inter_semibold_ttf, StudioFonts::inter_semibold_ttfSize);
    return face;
}
juce::Typeface::Ptr monoFace()
{
    static const auto face = juce::Typeface::createSystemTypefaceFor(StudioFonts::jetbrains_mono_ttf, StudioFonts::jetbrains_mono_ttfSize);
    return face;
}
juce::Point<float> polar(juce::Point<float> centre, float radius, float angle)
{
    return centre + juce::Point<float>(std::sin(angle) * radius, -std::cos(angle) * radius);
}
void arc(juce::Graphics& g, juce::Point<float> centre, float radius, float start, float end, float width, juce::Colour colour)
{
    if (end <= start) return;
    juce::Path path;
    path.addCentredArc(centre.x, centre.y, radius, radius, 0, start, end, true);
    g.setColour(colour);
    g.strokePath(path, juce::PathStrokeType(width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}
}

juce::Font font(float height, bool strong)
{
    return juce::Font(juce::FontOptions(strong ? strongFace() : regularFace()).withHeight(height));
}

juce::Font mono(float height)
{
    return juce::Font(juce::FontOptions(monoFace()).withHeight(height));
}

void surface(juce::Graphics& g, juce::Rectangle<float> bounds, juce::Colour base, float radius, bool recessed)
{
    if (bounds.isEmpty()) return;
    const auto inner = bounds.reduced(0.5f);
    juce::ColourGradient fill(base.brighter(recessed ? 0.01f : 0.07f), inner.getX(), inner.getY(),
                              base.darker(recessed ? 0.12f : 0.09f), inner.getX(), inner.getBottom(), false);
    if (!recessed) fill.addColour(0.42, base);
    g.setGradientFill(fill);
    g.fillRoundedRectangle(inner, radius);
    g.setColour(recessed ? juce::Colours::black.withAlpha(0.65f) : edge.withAlpha(0.95f));
    g.drawRoundedRectangle(inner, radius, 1.0f);
    g.setColour(juce::Colours::white.withAlpha(recessed ? 0.025f : 0.055f));
    g.drawHorizontalLine(static_cast<int>(inner.getY() + 1.5f), inner.getX() + radius, inner.getRight() - radius);
}

LookAndFeel::LookAndFeel()
{
    setColour(juce::TextButton::buttonColourId, raised);
    setColour(juce::TextButton::buttonOnColourId, amber);
    setColour(juce::TextButton::textColourOffId, ink);
    setColour(juce::TextButton::textColourOnId, chassis);
    setColour(juce::Slider::rotarySliderFillColourId, amber);
    setColour(juce::Slider::rotarySliderOutlineColourId, edge);
    setColour(juce::Slider::thumbColourId, secondary);
    setColour(juce::Slider::trackColourId, amber);
    setColour(juce::Slider::textBoxTextColourId, ink);
    setColour(juce::Slider::textBoxBackgroundColourId, chassis);
    setColour(juce::Slider::textBoxOutlineColourId, edge);
    setColour(juce::ComboBox::backgroundColourId, raised);
    setColour(juce::ComboBox::outlineColourId, edge);
    setColour(juce::ComboBox::textColourId, ink);
    setColour(juce::PopupMenu::backgroundColourId, well);
    setColour(juce::PopupMenu::textColourId, ink);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, amber);
    setColour(juce::PopupMenu::highlightedTextColourId, chassis);
    setColour(juce::TextEditor::backgroundColourId, chassis);
    setColour(juce::TextEditor::textColourId, ink);
    setColour(juce::TextEditor::outlineColourId, edge);
    setColour(juce::TextEditor::focusedOutlineColourId, amber);
    setColour(juce::CaretComponent::caretColourId, amber);
}

juce::Font LookAndFeel::getTextButtonFont(juce::TextButton& button, int height)
{
    const bool numeric = static_cast<bool>(button.getProperties().getWithDefault("studioNumeric", false));
    const bool primary = static_cast<bool>(button.getProperties().getWithDefault("studioPrimary", false));
    const auto size = juce::jlimit(11.0f, 15.5f, static_cast<float>(height) * 0.54f);
    return numeric ? mono(size) : font(size, button.getToggleState() || primary);
}

juce::Font LookAndFeel::getComboBoxFont(juce::ComboBox& box)
{
    const auto size = juce::jlimit(11.0f, 14.5f, static_cast<float>(box.getHeight()) * 0.54f);
    return static_cast<bool>(box.getProperties().getWithDefault("studioNumeric", false)) ? mono(size) : font(size);
}

juce::Font LookAndFeel::getPopupMenuFont() { return font(14.0f); }

void LookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& background, bool hover, bool down)
{
    auto bounds = button.getLocalBounds().toFloat().reduced(0.75f);
    const bool selected = button.getToggleState();
    const bool primary = static_cast<bool>(button.getProperties().getWithDefault("studioPrimary", false));
    if (down) bounds = bounds.reduced(0.8f);
    auto colour = primary ? amber : background;
    if (hover) colour = colour.brighter(selected ? 0.07f : 0.14f);
    if (down) colour = colour.darker(0.15f);
    if (!button.isEnabled()) colour = colour.interpolatedWith(well, 0.66f);
    if ((selected || primary) && button.isEnabled())
    {
        g.setColour(colour.withAlpha(0.15f));
        g.fillRoundedRectangle(bounds.expanded(0.6f), 6.0f);
        juce::ColourGradient fill(colour.brighter(0.13f), bounds.getX(), bounds.getY(), colour.darker(0.12f), bounds.getX(), bounds.getBottom(), false);
        g.setGradientFill(fill);
        g.fillRoundedRectangle(bounds, 5.5f);
        g.setColour(colour.brighter(0.18f));
        g.drawRoundedRectangle(bounds, 5.5f, 0.9f);
    }
    else surface(g, bounds, colour, 5.5f, down || !button.isEnabled());
    if (button.hasKeyboardFocus(true))
    {
        g.setColour(amber.withAlpha(0.85f));
        g.drawRoundedRectangle(bounds.reduced(1.5f), 4.5f, 1.2f);
    }
}

void LookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& button, bool, bool down)
{
    const auto f = getTextButtonFont(button, button.getHeight());
    const bool primary = static_cast<bool>(button.getProperties().getWithDefault("studioPrimary", false));
    const auto colour = primary ? (button.isEnabled() ? chassis : secondary)
                                : button.findColour(button.getToggleState() ? juce::TextButton::textColourOnId : juce::TextButton::textColourOffId);
    g.setColour(colour.withMultipliedAlpha(button.isEnabled() ? 1.0f : 0.42f));
    g.setFont(f);
    auto area = button.getLocalBounds().reduced(3, 1);
    if (down) area.translate(0, 1);
    g.drawFittedText(button.getButtonText(), area, juce::Justification::centred, 1);
}

void LookAndFeel::drawComboBox(juce::Graphics& g, int width, int height, bool down, int, int, int, int, juce::ComboBox& box)
{
    auto r = juce::Rectangle<float>(0, 0, static_cast<float>(width), static_cast<float>(height)).reduced(0.8f);
    const auto colour = box.isMouseOver() ? raised.brighter(0.1f) : raised;
    surface(g, r, colour, 5.5f, down);
    const auto cx = r.getRight() - 13.0f, cy = r.getCentreY();
    juce::Path arrow;
    arrow.startNewSubPath(cx - 4.6f, cy - 2.0f);
    arrow.lineTo(cx, cy + 2.5f);
    arrow.lineTo(cx + 4.6f, cy - 2.0f);
    g.setColour(secondary);
    g.strokePath(arrow, juce::PathStrokeType(1.35f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    if (box.hasKeyboardFocus(true))
    {
        g.setColour(amber.withAlpha(0.8f));
        g.drawRoundedRectangle(r.reduced(1.0f), 4.5f, 1.0f);
    }
}

void LookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label)
{
    label.setBounds(8, 1, juce::jmax(1, box.getWidth() - 29), juce::jmax(1, box.getHeight() - 2));
    label.setFont(getComboBoxFont(box));
    label.setJustificationType(juce::Justification::centredLeft);
}

juce::Label* LookAndFeel::createSliderTextBox(juce::Slider& slider)
{
    auto* label = juce::LookAndFeel_V4::createSliderTextBox(slider);
    label->setFont(mono(slider.getSliderStyle() == juce::Slider::IncDecButtons ? 15.5f : 14.0f));
    label->setJustificationType(juce::Justification::centred);
    label->getProperties().set("studioReadout", true);
    return label;
}

void LookAndFeel::drawLabel(juce::Graphics& g, juce::Label& label)
{
    if (!label.getProperties().contains("studioReadout") || label.isBeingEdited())
    {
        juce::LookAndFeel_V4::drawLabel(g, label);
        return;
    }
    surface(g, label.getLocalBounds().toFloat().reduced(0.8f), chassis, 3.5f, true);
    g.setColour(label.findColour(juce::Label::textColourId));
    g.setFont(label.getFont());
    g.drawFittedText(label.getText(), label.getLocalBounds().reduced(3, 1), juce::Justification::centred, 1);
}

int LookAndFeel::getSliderThumbRadius(juce::Slider&) { return 6; }

void LookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                                   float, float, juce::Slider::SliderStyle, juce::Slider& slider)
{
    const float mid = static_cast<float>(y) + height * 0.5f;
    const bool preview = slider.getName() == "previewPosition";
    const float trackHeight = preview ? 7.0f : 5.0f;
    const auto track = juce::Rectangle<float>(static_cast<float>(x), mid - trackHeight * 0.5f, static_cast<float>(width), trackHeight);
    surface(g, track, chassis, trackHeight * 0.5f, true);
    if (slider.getName() == "waveformScroll")
    {
        const auto fraction = juce::jlimit(0.0f, 1.0f, static_cast<float>(slider.getProperties().getWithDefault("visibleFraction", 1.0f)));
        const auto thumbWidth = juce::jlimit(24.0f, track.getWidth(), track.getWidth() * fraction);
        const auto left = track.getX() + (track.getWidth() - thumbWidth) * static_cast<float>(slider.getValue());
        surface(g, {left, mid - 3.5f, thumbWidth, 7.0f}, raised.brighter(slider.isMouseOver() ? 0.2f : 0.07f), 3.5f);
        return;
    }
    const auto active = slider.findColour(juce::Slider::trackColourId).withMultipliedAlpha(slider.isEnabled() ? 1.0f : 0.3f);
    const auto thumb = juce::jlimit(track.getX(), track.getRight(), sliderPos);
    g.setColour(active.withAlpha(0.9f));
    g.fillRoundedRectangle(track.withWidth(thumb - track.getX()), trackHeight * 0.5f);
    const float radius = slider.isMouseOver() || slider.isMouseButtonDown() ? 5.8f : 4.6f;
    g.setColour(chassis);
    g.fillEllipse(thumb-radius-1, mid-radius-1, 2*radius+2, 2*radius+2);
    g.setColour(slider.getName() == "sensitivity" || preview ? amber : secondary);
    g.fillEllipse(thumb-radius, mid-radius, radius*2, radius*2);
    g.setColour(juce::Colours::white.withAlpha(0.18f));
    g.drawEllipse(thumb-radius, mid-radius, radius*2, radius*2, 0.8f);
    if (preview && slider.hasKeyboardFocus(true))
    {
        g.setColour(amber.withAlpha(0.75f));
        g.drawRoundedRectangle(track.expanded(2.0f), trackHeight * 0.5f + 2.0f, 1.0f);
    }
}

void LookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height, float proportion,
                                   float start, float end, juce::Slider& slider)
{
    const auto bounds = juce::Rectangle<float>(static_cast<float>(x), static_cast<float>(y), static_cast<float>(width), static_cast<float>(height));
    const auto centre = bounds.getCentre();
    const float radius = juce::jmax(5.0f, juce::jmin(bounds.getWidth(), bounds.getHeight()) * 0.43f);
    const float angle = start + (end - start) * juce::jlimit(0.0f, 1.0f, proportion);
    const auto ambient = slider.isEnabled() ? amber : muted;

    // Fixed tick scale, then the recessed track and active portion.
    for (int tick = 0; tick <= 24; ++tick)
    {
        const float a = start + (end - start) * static_cast<float>(tick) / 24.0f;
        const float length = tick % 4 == 0 ? 4.0f : 2.3f;
        g.setColour((a <= angle ? ambient : secondary).withAlpha(a <= angle ? 0.7f : 0.35f));
        g.drawLine({polar(centre, radius + 1.5f, a), polar(centre, radius + 1.5f - length, a)}, 0.9f);
    }
    const float ring = radius * 0.78f;
    arc(g, centre, ring, start, end, 5.2f, juce::Colours::black.withAlpha(0.9f));
    arc(g, centre, ring, start, end, 3.7f, edge.withAlpha(0.9f));
    arc(g, centre, ring, start, angle, 3.8f, ambient.withAlpha(0.94f));

    // Dark radial-metal cap, drawn as native vector geometry at the current size.
    const float cap = radius * 0.60f;
    auto dial = juce::Rectangle<float>(centre.x - cap, centre.y - cap, 2 * cap, 2 * cap);
    g.setColour(juce::Colours::black.withAlpha(0.75f));
    g.fillEllipse(dial.expanded(2.0f).translated(0.0f, 1.6f));
    juce::ColourGradient rim(juce::Colour(0xff464a52), dial.getTopLeft(), juce::Colour(0xff090a0c), dial.getBottomRight(), false);
    g.setGradientFill(rim); g.fillEllipse(dial.expanded(1.0f));
    auto face = dial.reduced(1.2f);
    juce::ColourGradient metal(juce::Colour(0xff414852), face.getTopLeft(), juce::Colour(0xff191e25), face.getBottomRight(), false);
    metal.addColour(0.52, juce::Colour(0xff2a3039));
    g.setGradientFill(metal); g.fillEllipse(face);
    // A low-contrast machined finish gives the cap its tactile radial character.
    for(int i=0;i<40;++i)
    {
        const auto a=juce::MathConstants<float>::twoPi*static_cast<float>(i)/40.0f;
        const auto sheen=0.015f+0.025f*std::max(0.0f,std::cos(a*2.0f-0.5f));
        g.setColour(juce::Colours::white.withAlpha(sheen));
        g.drawLine({polar(centre,cap*0.09f,a),polar(centre,cap*0.92f,a)},0.6f);
    }
    g.setColour(juce::Colours::white.withAlpha(0.055f)); g.drawEllipse(face, 0.8f);
    g.setColour(slider.isMouseButtonDown() ? amber : secondary);
    g.drawLine({polar(centre, cap * 0.52f, angle), polar(centre, cap * 0.91f, angle)}, 2.2f);
    if (slider.hasKeyboardFocus(true))
    {
        g.setColour(amber.withAlpha(0.65f)); g.drawEllipse(dial.expanded(4.0f), 1.2f);
    }
}
}
