#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <algorithm>
#include <cstdio>
#include <cmath>

namespace
{
constexpr float defaultParameterValue = 0.5f;
constexpr float epsilonBypass = 0.0001f;
constexpr double smoothingRampSeconds = 0.02;
constexpr int64 minimumRnnoiseModelBytes = 64 * 1024;
constexpr int64 minimumDereverbModelBytes = 256 * 1024;
const juce::String reverbLevelParameterId { "reverbLevel" };
const juce::String noiseLevelParameterId  { "noiseLevel" };
const juce::String fineTuneParameterId    { "fineTune" };
} // namespace

CleanVoiceAudioProcessor::CleanVoiceAudioProcessor()
    : AudioProcessor(BusesProperties()
                    #if ! JucePlugin_IsMidiEffect
                     #if ! JucePlugin_IsSynth
                      .withInput("Input", juce::AudioChannelSet::stereo(), true)
                     #endif
                      .withOutput("Output", juce::AudioChannelSet::stereo(), true)
                    #endif
                      ),
      juce::Thread("CleanVoiceDereverbWorker"),
      parameters(*this, nullptr, "PARAMETERS", createParameterLayout())
{
    startThread();
}

CleanVoiceAudioProcessor::~CleanVoiceAudioProcessor()
{
    stopThread(1000);
    releaseResources();
}

CleanVoiceAudioProcessor::APVTS::ParameterLayout CleanVoiceAudioProcessor::createParameterLayout()
{
    APVTS::ParameterLayout layout;

    const auto normalizedRange = juce::NormalisableRange<float> { 0.0f, 1.0f };

    layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { reverbLevelParameterId, 1 },
                                                            "Reverb",
                                                            normalizedRange,
                                                            defaultParameterValue));
    layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { noiseLevelParameterId, 1 },
                                                            "Noise",
                                                            normalizedRange,
                                                            defaultParameterValue));
    layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID { fineTuneParameterId, 1 },
                                                            "FineTune",
                                                            normalizedRange,
                                                            defaultParameterValue));

    return layout;
}

void CleanVoiceAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(sampleRate, samplesPerBlock);
    currentSampleRateHz = sampleRate;
    rnnoiseSampleRateSupported = std::abs(sampleRate - 48000.0) < 0.5;

    if (! rnnoiseSampleRateSupported)
        juce::Logger::writeToLog("RNNoise is tuned for 48 kHz input. Noise suppression is bypassed without resampling.");

    reverbSmoothed.reset(sampleRate, smoothingRampSeconds);
    noiseSmoothed.reset(sampleRate, smoothingRampSeconds);
    fineTuneSmoothed.reset(sampleRate, smoothingRampSeconds);
    reverbSmoothed.setCurrentAndTargetValue(defaultParameterValue);
    noiseSmoothed.setCurrentAndTargetValue(defaultParameterValue);
    fineTuneSmoothed.setCurrentAndTargetValue(defaultParameterValue);

    if (customModel != nullptr)
    {
        rnnoise_model_free(customModel);
        customModel = nullptr;
    }

    const auto modelFile = getModelDirectory().getChildFile("rnnoise_model.dat");

    if (modelFile.existsAsFile())
    {
        if (auto* modelHandle = std::fopen(modelFile.getFullPathName().toRawUTF8(), "rb"))
        {
            customModel = rnnoise_model_from_file(modelHandle);
            std::fclose(modelHandle);
        }
        if (customModel == nullptr)
            juce::Logger::writeToLog("RNNoise model loading failed: " + modelFile.getFullPathName());
    }
    else
    {
        juce::Logger::writeToLog("RNNoise model not found, using built-in model: " + modelFile.getFullPathName());
    }

    for (auto& channelState : channelStates)
    {
        if (channelState.state != nullptr)
        {
            rnnoise_destroy(channelState.state);
            channelState.state = nullptr;
        }

        channelState.state = rnnoise_create(customModel);
        if (channelState.state == nullptr)
            juce::Logger::writeToLog("RNNoise state initialization failed.");

        channelState.bufferedSamples = 0;
        channelState.outputReadIndex = 0;
        channelState.outputAvailableSamples = 0;
        channelState.inputFrame.fill(0.0f);
        channelState.denoisedFrame.fill(0.0f);
        channelState.mixedFrame.fill(0.0f);
    }

    resetDereverbState(juce::jlimit(1, maxSupportedChannels, getTotalNumInputChannels()));
    initializeDereverbModel();
    logParameterListIfNeeded();

    // Prepare DSP objects and state here.
}

void CleanVoiceAudioProcessor::releaseResources()
{
    for (auto& channelState : channelStates)
    {
        if (channelState.state != nullptr)
        {
            rnnoise_destroy(channelState.state);
            channelState.state = nullptr;
        }

        channelState.bufferedSamples = 0;
        channelState.outputReadIndex = 0;
        channelState.outputAvailableSamples = 0;
    }

    if (customModel != nullptr)
    {
        rnnoise_model_free(customModel);
        customModel = nullptr;
    }

    const juce::ScopedLock lock(dereverbLock);
    dereverbState.requestPending = false;
    dereverbState.resultReady = false;

#if CLEANVOICE_USE_ONNX_RUNTIME
    onnxSession.reset();
    onnxEnv.reset();
    onnxRuntimeLibrary.close();
#endif
}

#if ! JucePlugin_IsMidiEffect
bool CleanVoiceAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
   #if JucePlugin_IsSynth
    juce::ignoreUnused(layouts);
    return true;
   #else
    const auto mainOut = layouts.getMainOutputChannelSet();

    if (mainOut != juce::AudioChannelSet::mono() && mainOut != juce::AudioChannelSet::stereo())
        return false;

   #if ! JucePlugin_IsSynth
    if (mainOut != layouts.getMainInputChannelSet())
        return false;
   #endif

    return true;
   #endif
}
#endif

void CleanVoiceAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;

    const auto* reverbValue = parameters.getRawParameterValue(reverbLevelParameterId);
    const auto* noiseValue = parameters.getRawParameterValue(noiseLevelParameterId);
    const auto* fineTuneValue = parameters.getRawParameterValue(fineTuneParameterId);
    jassert(reverbValue != nullptr && noiseValue != nullptr && fineTuneValue != nullptr);

    const float reverbAmt = reverbValue != nullptr ? reverbValue->load() : defaultParameterValue;
    const float noiseAmt = noiseValue != nullptr ? noiseValue->load() : defaultParameterValue;
    const float fineTuneAmt = fineTuneValue != nullptr ? fineTuneValue->load() : defaultParameterValue;

    reverbSmoothed.setTargetValue(reverbAmt);
    noiseSmoothed.setTargetValue(noiseAmt);
    fineTuneSmoothed.setTargetValue(fineTuneAmt);

    juce::ignoreUnused(fineTuneAmt);

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();
    const auto channelsToProcess = juce::jmin(maxSupportedChannels, totalNumInputChannels);
    const auto samplesPerBuffer = buffer.getNumSamples();

    if (samplesPerBuffer > maxBlockSamples)
    {
        juce::Logger::writeToLog("Block size exceeds max scratch capacity. Bypassing processing for this block.");
        return;
    }

    for (auto channel = totalNumInputChannels; channel < totalNumOutputChannels; ++channel)
        buffer.clear(channel, 0, buffer.getNumSamples());

    for (int channel = 0; channel < channelsToProcess; ++channel)
        std::copy_n(buffer.getReadPointer(channel), static_cast<size_t>(samplesPerBuffer), originalInputBuffer[static_cast<size_t>(channel)].begin());

    if (shouldBypassProcessing(noiseAmt, reverbAmt))
    {
        for (int channel = 0; channel < channelsToProcess; ++channel)
            std::copy_n(originalInputBuffer[static_cast<size_t>(channel)].begin(), static_cast<size_t>(samplesPerBuffer), buffer.getWritePointer(channel));

        return;
    }

    for (int channel = 0; channel < channelsToProcess; ++channel)
    {
        auto* channelData = buffer.getWritePointer(channel);
        auto& channelState = channelStates[static_cast<size_t>(channel)];

        if (channelState.state == nullptr || ! rnnoiseSampleRateSupported)
            continue;

        for (int sampleIndex = 0; sampleIndex < samplesPerBuffer; ++sampleIndex)
        {
            const float inputSample = channelData[sampleIndex];

            channelState.inputFrame[static_cast<size_t>(channelState.bufferedSamples)] = inputSample;
            ++channelState.bufferedSamples;

            if (channelState.bufferedSamples == rnnoiseFrameSize)
            {
                rnnoise_process_frame(channelState.state,
                                      channelState.denoisedFrame.data(),
                                      channelState.inputFrame.data());

                for (int frameSample = 0; frameSample < rnnoiseFrameSize; ++frameSample)
                {
                    const float dry = channelState.inputFrame[static_cast<size_t>(frameSample)];
                    const float denoised = channelState.denoisedFrame[static_cast<size_t>(frameSample)];
                    const float smoothedNoise = noiseSmoothed.getNextValue();
                    channelState.mixedFrame[static_cast<size_t>(frameSample)] = ((1.0f - smoothedNoise) * dry) + (smoothedNoise * denoised);
                }

                channelState.bufferedSamples = 0;
                channelState.outputReadIndex = 0;
                channelState.outputAvailableSamples = rnnoiseFrameSize;
            }

            if (channelState.outputAvailableSamples > 0)
            {
                channelData[sampleIndex] = channelState.mixedFrame[static_cast<size_t>(channelState.outputReadIndex)];
                ++channelState.outputReadIndex;
                --channelState.outputAvailableSamples;
            }
            else
            {
                channelData[sampleIndex] = inputSample;
            }
        }
    }

    {
        const juce::ScopedTryLock lock(dereverbLock);

        if (lock.isLocked())
        {
            if (dereverbState.resultReady)
            {
                dereverbState.outputChunk = dereverbState.pendingChunk;
                dereverbState.resultReady = false;
                dereverbState.outputReadIndex = 0;
                dereverbState.outputAvailableSamples = dereverbChunkSize;
            }

            dereverbState.activeChannels = channelsToProcess;

            for (int sampleIndex = 0; sampleIndex < samplesPerBuffer; ++sampleIndex)
            {
                const float smoothedReverb = reverbSmoothed.getNextValue();
                const float smoothedFineTune = fineTuneSmoothed.getNextValue();

                for (int channel = 0; channel < channelsToProcess; ++channel)
                    dereverbState.inputChunk[static_cast<size_t>(channel)][static_cast<size_t>(dereverbState.inputWriteIndex)] =
                        buffer.getReadPointer(channel)[sampleIndex];

                ++dereverbState.inputWriteIndex;

                if (dereverbState.inputWriteIndex == dereverbChunkSize)
                {
                    queueDereverbChunkIfReady();
                    dereverbState.inputWriteIndex = 0;
                }

                for (int channel = 0; channel < channelsToProcess; ++channel)
                {
                    auto* channelData = buffer.getWritePointer(channel);
                    const float inputSample = channelData[sampleIndex];

                    if (dereverbState.outputAvailableSamples > 0)
                    {
                        const auto outputIndex = static_cast<size_t>(dereverbState.outputReadIndex);
                        const float dereverbSample = dereverbState.outputChunk[static_cast<size_t>(channel)][outputIndex];
                        channelData[sampleIndex] = ((1.0f - smoothedReverb) * inputSample) + (smoothedReverb * dereverbSample);
                    }
                    else
                    {
                        channelData[sampleIndex] = inputSample;
                    }

                    // Final stage: use fineTune as global wet/dry control and clamp to float-safe range.
                    const float originalSample = originalInputBuffer[static_cast<size_t>(channel)][static_cast<size_t>(sampleIndex)];
                    const float cleanVoice = channelData[sampleIndex];
                    const float finalMix = (smoothedFineTune * cleanVoice) + ((1.0f - smoothedFineTune) * originalSample);
                    channelData[sampleIndex] = juce::jlimit(-1.0f, 1.0f, finalMix);
                }

                if (dereverbState.outputAvailableSamples > 0)
                {
                    ++dereverbState.outputReadIndex;
                    --dereverbState.outputAvailableSamples;
                }
            }
        }
        else
        {
            // If the background worker lock is busy, keep audio thread non-blocking and apply only final wet/dry + safety clamp.
            for (int sampleIndex = 0; sampleIndex < samplesPerBuffer; ++sampleIndex)
            {
                const float smoothedFineTune = fineTuneSmoothed.getNextValue();

                for (int channel = 0; channel < channelsToProcess; ++channel)
                {
                    auto* channelData = buffer.getWritePointer(channel);
                    const float originalSample = originalInputBuffer[static_cast<size_t>(channel)][static_cast<size_t>(sampleIndex)];
                    const float cleanVoice = channelData[sampleIndex];
                    const float finalMix = (smoothedFineTune * cleanVoice) + ((1.0f - smoothedFineTune) * originalSample);
                    channelData[sampleIndex] = juce::jlimit(-1.0f, 1.0f, finalMix);
                }
            }
        }
    }

    // Audio processing goes here. Keep this allocation-free for real-time safety.
    // Example: process mono/stereo channels in-place using buffer.getWritePointer(channel).
}

void CleanVoiceAudioProcessor::run()
{
    while (! threadShouldExit())
    {
        if (! startupModelCheckComplete)
            performStartupModelChecks();

        processDereverbChunk();
        wait(2);
    }
}

juce::File CleanVoiceAudioProcessor::getModelDirectory() const
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("CleanVoice")
        .getChildFile("Models");
}

bool CleanVoiceAudioProcessor::ensureModelFile(const juce::String& fileName, const juce::String& url, int64 minimumBytes)
{
    const auto modelDirectory = getModelDirectory();
    if (! modelDirectory.exists())
        modelDirectory.createDirectory();

    const auto targetFile = modelDirectory.getChildFile(fileName);

    if (targetFile.existsAsFile() && targetFile.getSize() >= minimumBytes)
        return true;

    juce::Logger::writeToLog("Downloading model: " + fileName);
    const auto task = juce::URL(url).downloadToFile(targetFile, {});

    if (task == nullptr)
    {
        juce::Logger::writeToLog("Model download failed to start: " + fileName);
        return false;
    }

    while (! threadShouldExit() && ! task->isFinished())
        wait(25);

    if (task->hadError() || ! targetFile.existsAsFile())
    {
        juce::Logger::writeToLog("Model download failed: " + fileName);
        return false;
    }

    if (targetFile.getSize() < minimumBytes)
    {
        juce::Logger::writeToLog("Model integrity check failed (file too small): " + fileName);
        return false;
    }

    juce::Logger::writeToLog("Model ready: " + fileName + ", size=" + juce::String(targetFile.getSize()));
    return true;
}

void CleanVoiceAudioProcessor::performStartupModelChecks()
{
    // Runs on the worker thread to avoid blocking audio/message threads.
    const bool rnnoiseReady = ensureModelFile("rnnoise_model.dat", "https://example.com/rnnoise_model.dat", minimumRnnoiseModelBytes);
    const bool dereverbReady = ensureModelFile("dereverb.onnx", "https://example.com/dereverb.onnx", minimumDereverbModelBytes);

    startupModelCheckSucceeded = rnnoiseReady && dereverbReady;
    startupModelCheckComplete = true;

    if (! startupModelCheckSucceeded)
        juce::Logger::writeToLog("One or more model downloads failed; processing will use built-in/stub fallbacks.");
}

void CleanVoiceAudioProcessor::initializeDereverbModel()
{
#if CLEANVOICE_USE_ONNX_RUNTIME
    try
    {
        onnxEnv = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_WARNING, "CleanVoice");

        Ort::SessionOptions sessionOptions;
        sessionOptions.SetIntraOpNumThreads(1);
        sessionOptions.SetInterOpNumThreads(1);
        sessionOptions.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_BASIC);

       #if defined(_WIN32)
        const auto modelPath = getModelDirectory().getChildFile("dereverb.onnx");
        if (! modelPath.existsAsFile())
        {
            juce::Logger::writeToLog("dereverb.onnx not found. Dereverb inference disabled.");
            return;
        }

        const auto runtimeDll = juce::File::getSpecialLocation(juce::File::currentApplicationFile).getSiblingFile("onnxruntime.dll");
        if (! runtimeDll.existsAsFile() || ! onnxRuntimeLibrary.open(runtimeDll.getFullPathName()))
        {
            juce::Logger::writeToLog("Failed to load onnxruntime.dll from plugin folder.");
            return;
        }

        onnxSession = std::make_unique<Ort::Session>(*(onnxEnv.get()), modelPath.getFullPathName().toWideCharPointer(), sessionOptions);
       #else
        const auto modelPath = getModelDirectory().getChildFile("dereverb.onnx");
        if (! modelPath.existsAsFile())
        {
            juce::Logger::writeToLog("dereverb.onnx not found. Dereverb inference disabled.");
            return;
        }

        onnxSession = std::make_unique<Ort::Session>(*(onnxEnv.get()), modelPath.getFullPathName().toRawUTF8(), sessionOptions);
       #endif
    }
    catch (const std::exception& error)
    {
        juce::Logger::writeToLog("Failed to initialize ONNX Runtime session: " + juce::String(error.what()));
        onnxSession.reset();
        onnxEnv.reset();
    }
#else
    // TODO: implement dereverb
#endif
}

void CleanVoiceAudioProcessor::resetDereverbState(int activeChannels)
{
    const juce::ScopedLock lock(dereverbLock);
    dereverbState.activeChannels = juce::jlimit(1, maxSupportedChannels, activeChannels);
    dereverbState.inputWriteIndex = 0;
    dereverbState.outputReadIndex = 0;
    dereverbState.outputAvailableSamples = 0;
    dereverbState.requestPending = false;
    dereverbState.resultReady = false;

    for (auto& channel : dereverbState.inputChunk)
        channel.fill(0.0f);
    for (auto& channel : dereverbState.pendingChunk)
        channel.fill(0.0f);
    for (auto& channel : dereverbState.outputChunk)
        channel.fill(0.0f);
}

void CleanVoiceAudioProcessor::queueDereverbChunkIfReady()
{
    if (dereverbState.requestPending)
        return;

    dereverbState.pendingChunk = dereverbState.inputChunk;
    dereverbState.requestPending = true;
}

bool CleanVoiceAudioProcessor::shouldBypassProcessing(float noiseAmount, float reverbAmount) const noexcept
{
    return std::abs(noiseAmount) <= epsilonBypass && std::abs(reverbAmount) <= epsilonBypass;
}

void CleanVoiceAudioProcessor::logParameterListIfNeeded()
{
    if (parameterListLogged)
        return;

    juce::Logger::writeToLog("CleanVoice parameter list:");
    const std::array<juce::String, 3> parameterIds { reverbLevelParameterId, noiseLevelParameterId, fineTuneParameterId };

    for (const auto& parameterId : parameterIds)
    {
        if (const auto* value = parameters.getRawParameterValue(parameterId); value != nullptr)
            juce::Logger::writeToLog(" - " + parameterId + " = " + juce::String(value->load()));
    }

    parameterListLogged = true;
}

void CleanVoiceAudioProcessor::processDereverbChunk()
{
    std::array<std::array<float, dereverbChunkSize>, maxSupportedChannels> inputChunk {};
    int channels = 0;

    {
        const juce::ScopedLock lock(dereverbLock);
        if (! dereverbState.requestPending)
            return;

        inputChunk = dereverbState.pendingChunk;
        channels = dereverbState.activeChannels;
        dereverbState.requestPending = false;
    }

    std::array<std::array<float, dereverbChunkSize>, maxSupportedChannels> outputChunk {};
    runDereverbInference(inputChunk, outputChunk, channels);

    const juce::ScopedLock lock(dereverbLock);
    dereverbState.pendingChunk = outputChunk;
    dereverbState.resultReady = true;
}

void CleanVoiceAudioProcessor::runDereverbInference(
    const std::array<std::array<float, dereverbChunkSize>, maxSupportedChannels>& input,
    std::array<std::array<float, dereverbChunkSize>, maxSupportedChannels>& output,
    int channels)
{
    juce::ignoreUnused(channels);

#if CLEANVOICE_USE_ONNX_RUNTIME
    if (onnxSession == nullptr)
    {
        output = input;
        return;
    }

    // TODO: implement dereverb
    output = input;
#else
    // TODO: implement dereverb
    output = input;
#endif
}

juce::AudioProcessorEditor* CleanVoiceAudioProcessor::createEditor()
{
    return new CleanVoiceAudioProcessorEditor(*this);
}

bool CleanVoiceAudioProcessor::hasEditor() const
{
    return true;
}

const juce::String CleanVoiceAudioProcessor::getName() const
{
    return JucePlugin_Name;
}

bool CleanVoiceAudioProcessor::acceptsMidi() const
{
   #if JucePlugin_WantsMidiInput
    return true;
   #else
    return false;
   #endif
}

bool CleanVoiceAudioProcessor::producesMidi() const
{
   #if JucePlugin_ProducesMidiOutput
    return true;
   #else
    return false;
   #endif
}

bool CleanVoiceAudioProcessor::isMidiEffect() const
{
   #if JucePlugin_IsMidiEffect
    return true;
   #else
    return false;
   #endif
}

double CleanVoiceAudioProcessor::getTailLengthSeconds() const
{
    return 0.0;
}

int CleanVoiceAudioProcessor::getNumPrograms()
{
    return 1;
}

int CleanVoiceAudioProcessor::getCurrentProgram()
{
    return 0;
}

void CleanVoiceAudioProcessor::setCurrentProgram(int index)
{
    juce::ignoreUnused(index);
}

const juce::String CleanVoiceAudioProcessor::getProgramName(int index)
{
    juce::ignoreUnused(index);
    return {};
}

void CleanVoiceAudioProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

void CleanVoiceAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    if (const auto state = parameters.copyState(); state.isValid())
    {
        if (auto xml = state.createXml())
            copyXmlToBinary(*xml, destData);
    }
}

void CleanVoiceAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (const auto xmlState = getXmlFromBinary(data, sizeInBytes); xmlState != nullptr)
    {
        if (const auto valueTree = juce::ValueTree::fromXml(*xmlState); valueTree.isValid())
            parameters.replaceState(valueTree);
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new CleanVoiceAudioProcessor();
}
