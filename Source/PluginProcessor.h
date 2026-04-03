#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <memory>

extern "C"
{
#include "rnnoise.h"
}

#if CLEANVOICE_USE_ONNX_RUNTIME
  #include <onnxruntime_cxx_api.h>
#endif

class CleanVoiceAudioProcessor final : public juce::AudioProcessor,
                                       private juce::Thread
{
public:
    using APVTS = juce::AudioProcessorValueTreeState;

    CleanVoiceAudioProcessor();
    ~CleanVoiceAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

   #if ! JucePlugin_IsMidiEffect
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
   #endif

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    APVTS parameters;

    static APVTS::ParameterLayout createParameterLayout();

private:
    static constexpr int maxSupportedChannels = 2;
    static constexpr int rnnoiseFrameSize = 480;
    static constexpr int dereverbChunkSize = 2048;
    static constexpr int maxBlockSamples = 8192;

    struct ChannelDenoiseState
    {
        DenoiseState* state = nullptr;
        std::array<float, rnnoiseFrameSize> inputFrame {};
        std::array<float, rnnoiseFrameSize> denoisedFrame {};
        std::array<float, rnnoiseFrameSize> mixedFrame {};
        int bufferedSamples = 0;
        int outputReadIndex = 0;
        int outputAvailableSamples = 0;
    };

    std::array<ChannelDenoiseState, maxSupportedChannels> channelStates {};
    RNNModel* customModel = nullptr;

    struct DereverbRuntimeState
    {
        std::array<std::array<float, dereverbChunkSize>, maxSupportedChannels> inputChunk {};
        std::array<std::array<float, dereverbChunkSize>, maxSupportedChannels> pendingChunk {};
        std::array<std::array<float, dereverbChunkSize>, maxSupportedChannels> outputChunk {};
        int inputWriteIndex = 0;
        int outputReadIndex = 0;
        int outputAvailableSamples = 0;
        int activeChannels = 0;
        bool requestPending = false;
        bool resultReady = false;
    };

    void run() override;
    void performStartupModelChecks();
    juce::File getModelDirectory() const;
    bool ensureModelFile(const juce::String& fileName, const juce::String& url, int64 minimumBytes);
    void initializeDereverbModel();
    void resetDereverbState(int activeChannels);
    void queueDereverbChunkIfReady();
    void processDereverbChunk();
    bool shouldBypassProcessing(float noiseAmount, float reverbAmount) const noexcept;
    void logParameterListIfNeeded();
    void runDereverbInference(const std::array<std::array<float, dereverbChunkSize>, maxSupportedChannels>& input,
                              std::array<std::array<float, dereverbChunkSize>, maxSupportedChannels>& output,
                              int channels);

    DereverbRuntimeState dereverbState;
    juce::CriticalSection dereverbLock;
    std::array<std::array<float, maxBlockSamples>, maxSupportedChannels> originalInputBuffer {};
    juce::LinearSmoothedValue<float> reverbSmoothed;
    juce::LinearSmoothedValue<float> noiseSmoothed;
    juce::LinearSmoothedValue<float> fineTuneSmoothed;
    bool rnnoiseSampleRateSupported = true;
    double currentSampleRateHz = 48000.0;
    bool startupModelCheckComplete = false;
    bool startupModelCheckSucceeded = false;
    bool parameterListLogged = false;

#if CLEANVOICE_USE_ONNX_RUNTIME
    juce::DynamicLibrary onnxRuntimeLibrary;
    std::unique_ptr<Ort::Env> onnxEnv;
    std::unique_ptr<Ort::Session> onnxSession;
#endif

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CleanVoiceAudioProcessor)
};
