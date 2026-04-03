#pragma once

#include <juce_gui_extra/juce_gui_extra.h>
#include <memory>

#include "PluginProcessor.h"

class CleanVoiceAudioProcessorEditor final : public juce::AudioProcessorEditor
{
public:
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;

    explicit CleanVoiceAudioProcessorEditor(CleanVoiceAudioProcessor&);
    ~CleanVoiceAudioProcessorEditor() override = default;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void configureSlider(juce::Slider& slider, juce::Label& label, const juce::String& labelText);

    CleanVoiceAudioProcessor& audioProcessor;

    juce::Slider reverbSlider;
    juce::Slider noiseSlider;
    juce::Slider fineTuneSlider;

    juce::Label reverbLabel;
    juce::Label noiseLabel;
    juce::Label fineTuneLabel;

    std::unique_ptr<SliderAttachment> reverbAttachment;
    std::unique_ptr<SliderAttachment> noiseAttachment;
    std::unique_ptr<SliderAttachment> fineTuneAttachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CleanVoiceAudioProcessorEditor)
};
