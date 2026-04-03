#include "PluginEditor.h"

namespace
{
constexpr int editorWidth = 480;
constexpr int editorHeight = 220;
constexpr int controlPadding = 16;
constexpr int labelHeight = 20;
constexpr int knobSize = 110;
const juce::String reverbLevelParameterId { "reverbLevel" };
const juce::String noiseLevelParameterId  { "noiseLevel" };
const juce::String fineTuneParameterId    { "fineTune" };
} // namespace

CleanVoiceAudioProcessorEditor::CleanVoiceAudioProcessorEditor(CleanVoiceAudioProcessor& p)
    : AudioProcessorEditor(&p), audioProcessor(p)
{
    configureSlider(reverbSlider, reverbLabel, "Reverb");
    configureSlider(noiseSlider, noiseLabel, "Noise");
    configureSlider(fineTuneSlider, fineTuneLabel, "FineTune");

    reverbAttachment = std::make_unique<SliderAttachment>(audioProcessor.parameters, reverbLevelParameterId, reverbSlider);
    noiseAttachment = std::make_unique<SliderAttachment>(audioProcessor.parameters, noiseLevelParameterId, noiseSlider);
    fineTuneAttachment = std::make_unique<SliderAttachment>(audioProcessor.parameters, fineTuneParameterId, fineTuneSlider);

    setSize(editorWidth, editorHeight);
}

void CleanVoiceAudioProcessorEditor::configureSlider(juce::Slider& slider, juce::Label& label, const juce::String& labelText)
{
    slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 72, 20);
    slider.setRange(0.0, 1.0, 0.001);
    addAndMakeVisible(slider);

    label.setText(labelText, juce::dontSendNotification);
    label.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(label);
}

void CleanVoiceAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colours::darkslategrey);
}

void CleanVoiceAudioProcessorEditor::resized()
{
    auto area = getLocalBounds().reduced(controlPadding);

    const int controlWidth = area.getWidth() / 3;
    const auto createControlArea = [&area, controlWidth]() mutable { return area.removeFromLeft(controlWidth); };

    auto reverbArea = createControlArea();
    auto noiseArea = createControlArea();
    auto fineTuneArea = area;

    reverbLabel.setBounds(reverbArea.removeFromTop(labelHeight));
    noiseLabel.setBounds(noiseArea.removeFromTop(labelHeight));
    fineTuneLabel.setBounds(fineTuneArea.removeFromTop(labelHeight));

    reverbSlider.setBounds(reverbArea.withSizeKeepingCentre(knobSize, knobSize));
    noiseSlider.setBounds(noiseArea.withSizeKeepingCentre(knobSize, knobSize));
    fineTuneSlider.setBounds(fineTuneArea.withSizeKeepingCentre(knobSize, knobSize));
}
