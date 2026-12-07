#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <vector>
#include <utility>
#include "FLResamplingEngine.h"
#include "NativeHeat.h"
#include "AnalogDrift.h"

class ConsoleLinkAudioProcessor;
struct ChannelGroupSnapshot
{
    uint64_t token = 0;
    int channel = 1;
    bool follow = true;
    float tolerance = 100;
};
struct GlobalVcaState
{
    GlobalVcaState() noexcept;
    std::atomic<bool> groupBypass[8];
    std::atomic<uintptr_t> groupMasterId[8];
    std::atomic<int> activeSlaves[8];
    std::atomic<float> groupTolerance[8];
    std::atomic<float> groupHeatDrive[8], groupHeatTone[8];
    std::atomic<bool> groupHeatBypass[8], groupAnalog[8];
    std::atomic<bool> groupToleranceBypass[8], groupHostBypassed[8];
    std::array<std::array<std::atomic<int>, 64>, 8> idUsers {};
    // Lifetime-protected registry for explicit UI actions only. Audio never locks it.
    juce::CriticalSection registryMutex;
    std::vector<ConsoleLinkAudioProcessor*> instances;
    std::array<std::vector<ChannelGroupSnapshot>, 8> undo;
    std::array<std::atomic<uint64_t>, 8> undoOwner {};
};
static_assert(std::atomic<float>::is_always_lock_free && std::atomic<uintptr_t>::is_always_lock_free
              && std::atomic<int>::is_always_lock_free && std::atomic<bool>::is_always_lock_free,
              "Console Link requires lock-free atomics");

class ConsoleLinkAudioProcessor final : public juce::AudioProcessor,
                                        private juce::AudioProcessorValueTreeState::Listener,
                                        private juce::Timer
{
public:
    ConsoleLinkAudioProcessor();
    ~ConsoleLinkAudioProcessor() override;
    void prepareToPlay(double, int) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;
    using AudioProcessor::processBlockBypassed;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.25; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;
    float getOutputRmsDb() const noexcept;
    float getOutputRmsDb(int channel) const noexcept;
    float getOutputPeakDb(int channel) const noexcept;
    float getHeatActivity() const;
    bool hasOutputClipped(int channel = -1) const noexcept;
    void resetOutputClip(int channel = -1) noexcept;
    int getEditorWidth() const noexcept { return editorWidth.load(); }
    void setEditorWidth(int width) noexcept { editorWidth.store(juce::jlimit(164, 1100, width)); }
    bool getAnalogActive() const noexcept;
    void toggleAnalogFromUi();
    bool hasMasterConflict() const noexcept { return conflict.load(std::memory_order_relaxed); }
    int getLinkedChannelCount() const noexcept;
    void randomiseChannelId();
    bool prepareGroup(bool enableFollow = true);
    bool undoGroupSetup();
    bool canUndoGroupSetup() const;
    float getEffectiveTolerance() const noexcept;
    bool isFollowingTolerance() const noexcept;
    bool hasDuplicateChannelId() const noexcept;
    bool hasFreeChannelIds() const noexcept { return !idsFull.load(); }
    juce::String getLinkStatus() const;
    float getStereoCorrelation() const noexcept { return meterCorrelation.load(); }
    struct ScopePoint { float left = 0, right = 0; };
    using ScopeFrame = std::array<ScopePoint, 256>;
    void addScopeViewer() noexcept { scopeViewers.fetch_add(1, std::memory_order_relaxed); }
    void removeScopeViewer() noexcept { scopeViewers.fetch_sub(1, std::memory_order_relaxed); }
    int readScopeFrame(ScopeFrame&) noexcept; // UI consumer; never called by the audio callback.
    uint64_t getMeterSequence() const noexcept { return meterSequence.load(); }
    uint32_t getMeterIdleThresholdMs() const noexcept { return static_cast<uint32_t>(juce::jmax(250.0f, maximumBlockMs.load() * 3)); }
    bool isTransportRunning() const noexcept { return transportRunning.load(); }
    int getEffectiveQuality() const noexcept { const auto c = acceptedConfig.load(); return (c & 16u) != 0 ? static_cast<int>(c & 15u) : 0; }
    bool hasPendingLatencyChange() const noexcept;
    juce::AudioProcessorValueTreeState apvts;

private:
    enum Param { mode, channelId, vcaGroup, localTrim, bypassAll,
                 lrLink, tolerance, phaseInvert, delta, hpf22, slew, crosstalk, mono, resamplingQuality,
                 globalTolerance, followTolerance, channelLock, toleranceBypass, autoLevel, stereoDifference, heatDrive, heatTone, heatBypass, heatExclude, postTrim, analog, analogExclude, numParams };
    static constexpr std::array<const char*, numParams> ids { "mode", "channelId", "vcaGroup", "localTrim", "bypassAll", "lrLink", "tolerance", "phaseInvert", "delta",
        "hpf22", "slew", "crosstalk", "mono", "resamplingQuality", "globalTolerance", "followTolerance",
        "channelLock", "toleranceBypass", "autoLevel", "stereoDifference", "heatDrive", "heatTone", "heatBypass", "heatExclude", "postTrim", "analog", "analogExclude" };
    static std::atomic<int> nextChannel;
    static std::atomic<uint64_t> nextInstance;
    const uint64_t instanceToken = nextInstance.fetch_add(1);
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void parameterChanged(const juce::String&, float) override;
    void timerCallback() override;
    void publishResolvedIdentity();
    void syncVca() noexcept;
    void releaseRegistration() noexcept;
    void releaseMaster() noexcept;
    float value(Param p) const noexcept { return values[static_cast<size_t>(p)].load(std::memory_order_relaxed); }
    bool enabled(Param p) const noexcept { return value(p) > 0.5f; }
    bool effectiveBuss() const noexcept { return (acceptedConfig.load() & 16u) != 0; }
    float unlockedTolerance() const noexcept;
    bool toleranceIsBypassed() const noexcept;
    void setParameterFromUi(const char*, float);
    bool applyIdentityBatch(const std::vector<std::pair<ConsoleLinkAudioProcessor*, int>>&, int group);
    struct HighPass
    {
        float b = 1, a = 0, x1 = 0, y1 = 0;
        void configure(double hz, double sr) noexcept;
        float tick(float x) noexcept;
    };
    // Small minimum-phase RC shelf variations. Not a calibrated SSL model.
    struct Signature { double gainDb = 0, lowDb = 0, highDb = 0, lowHz = 120, highHz = 6500; };
    struct ShelfPole
    {
        float b = 0, a = 0, x1 = 0, y1 = 0;
        float lowpass(float x) noexcept { const float y = b * (x + x1) - a * y1; x1 = x; y1 = y; return y; }
    };
    struct Voice
    {
        ShelfPole low, high;
        float gain = 1, lowDelta = 0, highDelta = 0;
        bool identity = false;
        float tick(float x) noexcept;
        float tickAnalog(float x, float tolerance, const std::array<float, 3>& drift) noexcept;
    };
    struct Lane { HighPass dc, sub, cross; float low = 0, high = 0; };
    void makeSignatures(double) noexcept;
    void selectVoices(int, bool, float, bool) noexcept;
    void updateTargets(bool initialise) noexcept;
    void updateOutputMeter(const juce::AudioBuffer<float>&, int) noexcept;
    void captureScope(const juce::AudioBuffer<float>&, int channels, uint32_t timestamp) noexcept;
    void updateBypassedMeters(const juce::AudioBuffer<float>&, int channels) noexcept;
    void wakeDsp(bool resampling) noexcept;
    void clearExtraOutputs(juce::AudioBuffer<float>&) const noexcept;
    void updateLatency();
    void configureResampling(bool active) noexcept;
    float delayDry(int channel, float input) noexcept;
    FLResamplingEngine resampler;
    flheat::NativeHeat heat;
    std::atomic<float> heatActivity { 0 };
    std::array<std::array<float, FLResamplingEngine::latency>, 2> dryHistory {};
    int dryPosition = 0;
    bool resamplingWasActive = false;
    bool dspSleeping = false, bypassMetersDormant = false;
    int warmupSamples = 0;
    std::atomic<int> editorWidth { 300 };
    std::atomic<float> lockedTolerance { 100 };
    std::atomic<bool> idsFull { false };
    std::array<std::atomic<float>, numParams> values {};
    juce::SharedResourcePointer<GlobalVcaState> globalVca;
    std::atomic_flag registrationGuard = ATOMIC_FLAG_INIT;
    std::atomic<bool> restoring { false }, hostBypassed { false }, conflict { false };
    int masterGroup = -1, slaveGroup = -1; // Protected by registrationGuard; never spun on in audio.
    int idGroup = -1, registeredId = -1;
    std::atomic<int> ownedGroup { -1 };
    uintptr_t masterId() const noexcept { return reinterpret_cast<uintptr_t>(this); }
    std::array<Signature, 128> signatures;
    std::array<Voice, 2> voices, previousVoices;
    std::array<Lane, 2> lanes;
    using Smooth = juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear>;
    Smooth trimGain, outputGain, wetMix, polarity, monoMix, deltaMix, hpfMix, slewMix, crossMix, signatureMix;
    Smooth toleranceMix, matchGain, matchMix, analogMix, analogWidth;
    consoleAnalog::Drift analogDrift;
    consoleAnalog::Drift::Frame analogFrame {};
    int analogIdentity = -1;
    void advanceAnalog() noexcept;
    float hfPole = 0, maxHighStep = 1;
    double preparedSampleRate = 0;
    int activeMode = -1, activeId = -1;
    float activeTolerance = -1, activeSpread = -1;
    bool activeLink = true;
    bool firstBlock = true;
    std::array<std::atomic<float>, 2> meterRms {}, meterPeak {};
    std::array<std::atomic<bool>, 2> meterClip {};
    std::array<double, 2> meterEnergy {};
    double meterPole = 0;
    double correlationL = 0, correlationR = 0, correlationCross = 0;
    double matchReference = 0, matchProcessed = 0;
    std::atomic<float> meterCorrelation { 1 };
    std::atomic<uint64_t> meterSequence { 0 };
    std::atomic<bool> transportRunning { false };
    std::atomic<uint32_t> acceptedConfig { 0 }, lastAudioTick { 0 };
    std::atomic<float> maximumBlockMs { 0 };
    // Audio producer / UI consumer. No queue reset while either thread can access it.
    std::array<ScopePoint, 512> scopeBuffer {};
    juce::AbstractFifo scopeFifo { 512 };
    std::atomic<int> scopeViewers { 0 };
    std::atomic<uint32_t> scopeLastTick { 0 };
    std::atomic_flag scopeReadGuard = ATOMIC_FLAG_INIT;
    int scopeBaseStride = 8, scopeCountdown = 0;
    uint32_t scopeRandom = 0x9e3779b9u;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ConsoleLinkAudioProcessor)
};
