#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cmath>
#include <algorithm>

namespace
{
// Some hosts send fractional normalised values even to boolean parameters.
// Expose the same discrete value before and after serialising APVTS state.
class StableBoolParameter final : public juce::AudioParameterBool
{
public:
    using juce::AudioParameterBool::AudioParameterBool;
    float getValue() const override { return get() ? 1.0f : 0.0f; }
};
}

std::atomic<int> ConsoleLinkAudioProcessor::nextChannel { 0 };
std::atomic<uint64_t> ConsoleLinkAudioProcessor::nextInstance { 1 };
GlobalVcaState::GlobalVcaState() noexcept
{
    for (int i = 0; i < 8; ++i)
    {
        groupHeatDrive[i].store(0); groupHeatTone[i].store(0); groupHeatBypass[i].store(true); groupAnalog[i].store(false);
        groupBypass[i].store(false);
        groupMasterId[i].store(0); activeSlaves[i].store(0);
        groupTolerance[i].store(100); groupToleranceBypass[i].store(false); groupHostBypassed[i].store(false);
        undoOwner[static_cast<size_t>(i)].store(0);
        for (auto& count : idUsers[static_cast<size_t>(i)]) count.store(0);
    }
}

juce::AudioProcessorValueTreeState::ParameterLayout ConsoleLinkAudioProcessor::createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    const auto id = [](const char* name) { return juce::ParameterID { name, 1 }; };
    const auto boolean = [&](const char* key, const char* name, bool initial) {
        layout.add(std::make_unique<StableBoolParameter>(id(key), name, initial));
    };
    layout.add(std::make_unique<juce::AudioParameterChoice>(id("mode"), "Mode", juce::StringArray { "Channel", "Buss" }, 0));
    layout.add(std::make_unique<juce::AudioParameterInt>(id("channelId"), "Channel ID", 1, 64, 1));
    layout.add(std::make_unique<juce::AudioParameterChoice>(id("vcaGroup"), "VCA Group", juce::StringArray { "Off", "1", "2", "3", "4", "5", "6", "7", "8" }, 0));
    const auto db = juce::AudioParameterFloatAttributes().withLabel("dB");
    layout.add(std::make_unique<juce::AudioParameterFloat>(id("localTrim"), "Preamp", juce::NormalisableRange<float> { -48, 48, 0.1f }, 0.0f, db));
    boolean("bypassAll", "Bypass All", false); boolean("lrLink", "L/R Link", true);
    layout.add(std::make_unique<juce::AudioParameterFloat>(id("tolerance"), "Tolerance", juce::NormalisableRange<float> { 0, 200, 0.1f }, 100.0f,
        juce::AudioParameterFloatAttributes().withLabel("%")));
    boolean("phaseInvert", "Phase Invert", false); boolean("delta", "Delta", false);
    boolean("hpf22", "HPF 22 Hz (legacy, inactive)", false); boolean("slew", "Slew", false);
    boolean("crosstalk", "Crosstalk", false); boolean("mono", "Mono", false);
    layout.add(std::make_unique<juce::AudioParameterChoice>(id("resamplingQuality"), "FL Resampling Quality",
        juce::StringArray { "Off / Native", "2-point linear", "6-point Hermite", "16-point sinc", "24-point sinc",
                            "32-point sinc", "64-point sinc", "128-point sinc", "256-point sinc", "512-point sinc" }, 0));
    layout.add(std::make_unique<juce::AudioParameterFloat>(id("globalTolerance"), "Global Tolerance", juce::NormalisableRange<float> {0, 200, 0.1f}, 100.0f, juce::AudioParameterFloatAttributes().withLabel("%")));
    boolean("followTolerance", "Follow Tolerance", true); boolean("channelLock", "Channel Lock", false);
    boolean("toleranceBypass", "Tolerance A/B", false); boolean("autoLevel", "Level Match", false);
    layout.add(std::make_unique<juce::AudioParameterFloat>(id("stereoDifference"), "Stereo Difference", juce::NormalisableRange<float> {0, 100, 1}, 100.0f, juce::AudioParameterFloatAttributes().withLabel("%")));
    layout.add(std::make_unique<juce::AudioParameterFloat>(id("heatDrive"), "HEAT Drive", juce::NormalisableRange<float> {-10, 10, 0.1f}, 0.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(id("heatTone"), "HEAT Tone", juce::NormalisableRange<float> {-10, 10, 0.1f}, 0.0f));
    boolean("heatBypass", "HEAT Group Bypass", false); boolean("heatExclude", "HEAT Channel Bypass", false);
    layout.add(std::make_unique<juce::AudioParameterFloat>(id("postTrim"), "Output Trim", juce::NormalisableRange<float> { -48, 48, 0.1f }, 0.0f, db));
    boolean("analog", "ANALOG", false); boolean("analogExclude", "ANALOG Channel Exclude", false);
    return layout;
}
ConsoleLinkAudioProcessor::ConsoleLinkAudioProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                     .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "ConsoleLinkState", createLayout())
{
    int previous = nextChannel.load(std::memory_order_relaxed);
    while (!nextChannel.compare_exchange_weak(previous, (previous + 1) % 64, std::memory_order_relaxed)) {}
    auto* channel = apvts.getParameter("channelId");
    channel->setValueNotifyingHost(channel->convertTo0to1(static_cast<float>(previous + 1)));
    for (size_t i = 0; i < ids.size(); ++i)
    {
        values[i].store(apvts.getRawParameterValue(ids[i])->load());
        apvts.addParameterListener(ids[i], this);
    }
    { const juce::ScopedLock lock(globalVca->registryMutex); globalVca->instances.push_back(this); }
    updateLatency(); syncVca(); startTimer(50);
}
ConsoleLinkAudioProcessor::~ConsoleLinkAudioProcessor()
{
    stopTimer();
    { const juce::ScopedLock lock(globalVca->registryMutex);
      auto& instances = globalVca->instances;
      instances.erase(std::remove(instances.begin(), instances.end(), this), instances.end()); }
    for (auto* id : ids) apvts.removeParameterListener(id, this);
    // Hosts must have stopped callbacks before deleting an AudioProcessor.
    releaseRegistration();
}
void ConsoleLinkAudioProcessor::publishResolvedIdentity()
{
    // Audio only reserves slots and updates atomics. Publish corrections to the
    // host off the audio thread, also when the editor has never been opened.
    if (restoring.load(std::memory_order_acquire)) return;
    for (auto p : { vcaGroup, channelId })
    {
        const auto index = static_cast<size_t>(p);
        const float resolved = values[index].load();
        if (apvts.getRawParameterValue(ids[index])->load() != resolved)
        {
            auto* parameter = apvts.getParameter(ids[index]);
            parameter->setValueNotifyingHost(parameter->convertTo0to1(resolved));
        }
    }
}
void ConsoleLinkAudioProcessor::timerCallback()
{
    publishResolvedIdentity();
}
void ConsoleLinkAudioProcessor::parameterChanged(const juce::String& id, float newValue)
{
    for (size_t i = 0; i < ids.size(); ++i)
        if (id == ids[i]) { values[i].store(newValue, std::memory_order_relaxed); break; }
    if (!restoring.load(std::memory_order_acquire))
    {
        if (id == "channelLock" && newValue > 0.5f) lockedTolerance.store(unlockedTolerance());
        if (id == "tolerance" && enabled(channelLock)) lockedTolerance.store(newValue);
        if (id == "mode" || id == "resamplingQuality") updateLatency();
        syncVca();
    }
}
void ConsoleLinkAudioProcessor::updateLatency()
{
    const auto desired = static_cast<uint32_t>(juce::jlimit(0, 9, static_cast<int>(value(resamplingQuality)))) | (enabled(mode) ? 16u : 0u);
    const auto old = acceptedConfig.load();
    const auto latencyOf = [](uint32_t config) { return (config & 16u) != 0 && (config & 15u) != 0 ? FLResamplingEngine::latency : 0; };
    const bool recentlyProcessing = juce::Time::getMillisecondCounter() - lastAudioTick.load() < static_cast<uint32_t>(juce::jmax(500.0f, maximumBlockMs.load() * 3));
    if (transportRunning.load() && recentlyProcessing && latencyOf(desired) != latencyOf(old)) return;
    acceptedConfig.store(desired);
    if (latencyOf(desired) != latencyOf(old)) setLatencySamples(latencyOf(desired));
}
bool ConsoleLinkAudioProcessor::hasPendingLatencyChange() const noexcept
{
    const auto desired = static_cast<uint32_t>(juce::jlimit(0, 9, static_cast<int>(value(resamplingQuality)))) | (enabled(mode) ? 16u : 0u);
    return desired != acceptedConfig.load();
}
void ConsoleLinkAudioProcessor::configureResampling(bool active) noexcept
{
    if (active == resamplingWasActive) return;
    resamplingWasActive = active; resampler.reset(); dryPosition = 0;
    for (auto& history : dryHistory) history.fill(0);
}
float ConsoleLinkAudioProcessor::delayDry(int channel, float input) noexcept
{
    auto& cell = dryHistory[static_cast<size_t>(channel)][static_cast<size_t>(dryPosition)];
    const float output = cell; cell = input; return output;
}
void ConsoleLinkAudioProcessor::releaseMaster() noexcept
{
    if (masterGroup < 0) return;
    const auto index = masterGroup;
    if (globalVca->groupMasterId[index].load(std::memory_order_acquire) == masterId())
    {
        // Clear while still owning the slot: a new owner cannot be overwritten by cleanup.
        globalVca->groupHeatDrive[index].store(0); globalVca->groupHeatTone[index].store(0); globalVca->groupHeatBypass[index].store(true); globalVca->groupAnalog[index].store(false);
        globalVca->groupBypass[index].store(false, std::memory_order_release);
        globalVca->groupTolerance[index].store(100); globalVca->groupToleranceBypass[index].store(false); globalVca->groupHostBypassed[index].store(false);
        globalVca->undoOwner[static_cast<size_t>(index)].store(0);
        globalVca->groupMasterId[index].store(0, std::memory_order_release);
    }
    masterGroup = -1;
    ownedGroup.store(-1, std::memory_order_release);
}
void ConsoleLinkAudioProcessor::releaseRegistration() noexcept
{
    releaseMaster();
    if (slaveGroup >= 0) globalVca->activeSlaves[slaveGroup].fetch_sub(1, std::memory_order_relaxed);
    slaveGroup = -1;
    if (idGroup >= 0) globalVca->idUsers[static_cast<size_t>(idGroup)][static_cast<size_t>(registeredId)].fetch_sub(1);
    idGroup = registeredId = -1;
}
void ConsoleLinkAudioProcessor::syncVca() noexcept
{
    if (restoring.load(std::memory_order_acquire)) return;
    // A listener can run concurrently with audio. Never spin or acquire a mutex here;
    // any overlapping change is reconciled again at the next block boundary.
    if (registrationGuard.test_and_set(std::memory_order_acquire)) return;
    const int group = juce::jlimit(0, 8, static_cast<int>(value(vcaGroup))) - 1;
    const bool isBuss = effectiveBuss(), bypassed = hostBypassed.load(std::memory_order_acquire);
    const int wantedMaster = isBuss ? group : -1;
    const int wantedSlave = !isBuss && !bypassed ? group : -1;
    if (masterGroup != wantedMaster) releaseMaster();
    if (slaveGroup != wantedSlave)
    {
        if (slaveGroup >= 0) globalVca->activeSlaves[slaveGroup].fetch_sub(1, std::memory_order_relaxed);
        slaveGroup = wantedSlave;
        if (slaveGroup >= 0) globalVca->activeSlaves[slaveGroup].fetch_add(1, std::memory_order_relaxed);
    }
    const int wantedIdGroup = !isBuss ? group : -1;
    const int wantedId = juce::jlimit(1, 64, static_cast<int>(value(channelId))) - 1;
    if (idGroup != wantedIdGroup || registeredId != wantedId)
    {
        if (idGroup >= 0) globalVca->idUsers[static_cast<size_t>(idGroup)][static_cast<size_t>(registeredId)].fetch_sub(1);
        idGroup = -1; registeredId = wantedId;
        if (wantedIdGroup >= 0)
        {
            // Bounded, lock-free reservation: concurrent duplications cannot
            // acquire the same signature. Prefer the saved/requested ID.
            for (int offset = 0; offset < 64; ++offset)
            {
                const int candidate = (wantedId + offset) % 64;
                int empty = 0;
                if (globalVca->idUsers[static_cast<size_t>(wantedIdGroup)][static_cast<size_t>(candidate)]
                        .compare_exchange_strong(empty, 1))
                {
                    idGroup = wantedIdGroup; registeredId = candidate;
                    values[channelId].store(static_cast<float>(candidate + 1));
                    idsFull.store(false);
                    break;
                }
            }
            if (idGroup < 0)
            {
                // There are only 64 signatures. Keep an overflow instance local
                // rather than silently reuse a signature inside the VCA group.
                values[vcaGroup].store(0); idsFull.store(true);
                if (slaveGroup >= 0) globalVca->activeSlaves[slaveGroup].fetch_sub(1);
                slaveGroup = -1;
            }
        }
    }
    bool collision = false;
    if (wantedMaster >= 0)
    {
        auto& owner = globalVca->groupMasterId[wantedMaster];
        if (masterGroup < 0)
        {
            uintptr_t empty = 0;
            // 1 reserves the slot while publishing its first coherent values.
            if (owner.compare_exchange_strong(empty, uintptr_t { 1 }, std::memory_order_acq_rel))
            {
                globalVca->groupHeatDrive[wantedMaster].store(value(heatDrive)); globalVca->groupHeatTone[wantedMaster].store(value(heatTone));
                globalVca->groupHeatBypass[wantedMaster].store(bypassed || enabled(heatBypass) || enabled(bypassAll));
                globalVca->groupAnalog[wantedMaster].store(!bypassed && !enabled(bypassAll) && enabled(analog));
                globalVca->groupBypass[wantedMaster].store(!bypassed && enabled(bypassAll), std::memory_order_release);
                globalVca->groupTolerance[wantedMaster].store(value(globalTolerance));
                globalVca->groupToleranceBypass[wantedMaster].store(!bypassed && enabled(toleranceBypass));
                globalVca->groupHostBypassed[wantedMaster].store(bypassed);
                owner.store(masterId(), std::memory_order_release);
                masterGroup = wantedMaster;
                ownedGroup.store(masterGroup, std::memory_order_release);
            }
            else collision = true;
        }
        if (masterGroup >= 0)
        {
            globalVca->groupHeatDrive[masterGroup].store(value(heatDrive)); globalVca->groupHeatTone[masterGroup].store(value(heatTone));
            globalVca->groupHeatBypass[masterGroup].store(bypassed || enabled(heatBypass) || enabled(bypassAll));
                globalVca->groupAnalog[masterGroup].store(!bypassed && !enabled(bypassAll) && enabled(analog));
            globalVca->groupBypass[masterGroup].store(!bypassed && enabled(bypassAll), std::memory_order_release);
            globalVca->groupTolerance[masterGroup].store(value(globalTolerance));
            globalVca->groupToleranceBypass[masterGroup].store(!bypassed && enabled(toleranceBypass));
            globalVca->groupHostBypassed[masterGroup].store(bypassed);
        }
    }
    conflict.store(collision, std::memory_order_release);
    registrationGuard.clear(std::memory_order_release);
}
int ConsoleLinkAudioProcessor::getLinkedChannelCount() const noexcept
{
    const int group = juce::jlimit(0, 8, static_cast<int>(value(vcaGroup))) - 1;
    return group >= 0 ? globalVca->activeSlaves[group].load(std::memory_order_relaxed) : 0;
}
void ConsoleLinkAudioProcessor::setParameterFromUi(const char* id, float v)
{
    auto* p = apvts.getParameter(id); p->beginChangeGesture(); p->setValueNotifyingHost(p->convertTo0to1(v)); p->endChangeGesture();
}
void ConsoleLinkAudioProcessor::randomiseChannelId()
{
    if (enabled(channelLock)) return;
    const juce::ScopedLock lock(globalVca->registryMutex);
    std::array<bool, 64> occupied {};
    const int group = static_cast<int>(value(vcaGroup));
    const int current = juce::jlimit(1, 64, static_cast<int>(value(channelId))) - 1;
    occupied[static_cast<size_t>(current)] = true;
    if (group > 0)
        for (auto* p : globalVca->instances)
            if (p != this && !p->effectiveBuss() && static_cast<int>(p->value(vcaGroup)) == group)
                occupied[static_cast<size_t>(juce::jlimit(1, 64, static_cast<int>(p->value(channelId))) - 1)] = true;
    const int first = juce::Random::getSystemRandom().nextInt(64);
    for (int i = 0; i < 64; ++i)
    {
        const int chosen = (first + i) % 64;
        if (!occupied[static_cast<size_t>(chosen)]) { idsFull.store(false); setParameterFromUi("channelId", static_cast<float>(chosen + 1)); return; }
    }
    idsFull.store(true);
}
bool ConsoleLinkAudioProcessor::applyIdentityBatch(const std::vector<std::pair<ConsoleLinkAudioProcessor*, int>>& plan, int group)
{
    // Explicit UI action only; caller holds registryMutex for lifetime safety.
    // Acquire once, never wait on audio. Existing reservations remain held
    // during permutations, so even a full group has no duplicate/empty window.
    std::vector<ConsoleLinkAudioProcessor*> held;
    held.reserve(plan.size());
    const auto release = [&]() { for (auto* p : held) p->registrationGuard.clear(std::memory_order_release); };
    std::array<bool, 64> oldIds {}, newIds {}, reserved {};
    for (const auto& entry : plan)
    {
        auto* p = entry.first;
        if (p->registrationGuard.test_and_set(std::memory_order_acquire)) { release(); return false; }
        held.push_back(p);
        if (p->idGroup != group || p->registeredId < 0 || p->effectiveBuss() || p->enabled(channelLock)
            || static_cast<int>(p->value(vcaGroup)) != group + 1 || entry.second < 1 || entry.second > 64
            || newIds[static_cast<size_t>(entry.second - 1)]) { release(); return false; }
        oldIds[static_cast<size_t>(p->registeredId)] = true;
        newIds[static_cast<size_t>(entry.second - 1)] = true;
    }
    for (size_t id = 0; id < 64; ++id)
        if (newIds[id] && !oldIds[id])
        {
            int empty = 0;
            if (!globalVca->idUsers[static_cast<size_t>(group)][id].compare_exchange_strong(empty, 1))
            {
                for (size_t undo = 0; undo < 64; ++undo)
                    if (reserved[undo]) globalVca->idUsers[static_cast<size_t>(group)][undo].fetch_sub(1);
                release(); return false;
            }
            reserved[id] = true;
        }
    for (size_t id = 0; id < 64; ++id)
        if (oldIds[id] && !newIds[id]) globalVca->idUsers[static_cast<size_t>(group)][id].fetch_sub(1);
    for (const auto& entry : plan)
    {
        entry.first->registeredId = entry.second - 1;
        entry.first->values[channelId].store(static_cast<float>(entry.second));
        entry.first->idsFull.store(false);
    }
    for (const auto& entry : plan) entry.first->setParameterFromUi("channelId", static_cast<float>(entry.second));
    release(); return !plan.empty();
}
bool ConsoleLinkAudioProcessor::prepareGroup(bool enableFollow)
{
    const int group = static_cast<int>(value(vcaGroup)) - 1;
    if (!effectiveBuss() || group < 0 || ownedGroup.load() != group) return false;
    const juce::ScopedLock lock(globalVca->registryMutex);
    std::vector<ChannelGroupSnapshot> history;
    std::vector<std::pair<ConsoleLinkAudioProcessor*, int>> plan;
    std::array<bool, 64> occupied {};
    for (auto* p : globalVca->instances)
        if (!p->effectiveBuss() && static_cast<int>(p->value(vcaGroup)) == group + 1 && p->enabled(channelLock))
            occupied[static_cast<size_t>(juce::jlimit(1, 64, static_cast<int>(p->value(channelId))) - 1)] = true;
    std::array<int, 64> freeIds {};
    int available = 0;
    for (int id = 0; id < 64; ++id) if (!occupied[static_cast<size_t>(id)]) freeIds[static_cast<size_t>(available++)] = id;
    for (auto* p : globalVca->instances)
    {
        if (p->effectiveBuss() || static_cast<int>(p->value(vcaGroup)) != group + 1 || p->enabled(channelLock)) continue;
        if (available == 0) return false;
        history.push_back({p->instanceToken, static_cast<int>(p->value(channelId)), p->enabled(followTolerance), p->value(tolerance)});
        const int pick = juce::Random::getSystemRandom().nextInt(available);
        plan.emplace_back(p, freeIds[static_cast<size_t>(pick)] + 1);
        freeIds[static_cast<size_t>(pick)] = freeIds[static_cast<size_t>(--available)];
    }
    if (!applyIdentityBatch(plan, group)) return false;
    if (enableFollow) for (const auto& entry : plan) entry.first->setParameterFromUi("followTolerance", 1);
    globalVca->undo[static_cast<size_t>(group)] = std::move(history);
    globalVca->undoOwner[static_cast<size_t>(group)].store(instanceToken);
    return true;
}
bool ConsoleLinkAudioProcessor::canUndoGroupSetup() const
{
    const int group = static_cast<int>(value(vcaGroup)) - 1;
    if (group < 0 || ownedGroup.load() != group) return false;
    const juce::ScopedLock lock(globalVca->registryMutex); return globalVca->undoOwner[static_cast<size_t>(group)].load() == instanceToken && !globalVca->undo[static_cast<size_t>(group)].empty();
}
bool ConsoleLinkAudioProcessor::undoGroupSetup()
{
    const int group = static_cast<int>(value(vcaGroup)) - 1;
    if (group < 0 || ownedGroup.load() != group || globalVca->undoOwner[static_cast<size_t>(group)].load() != instanceToken) return false;
    const juce::ScopedLock lock(globalVca->registryMutex);
    auto& history = globalVca->undo[static_cast<size_t>(group)];
    std::vector<std::pair<ConsoleLinkAudioProcessor*, int>> plan;
    for (const auto& saved : history)
        for (auto* p : globalVca->instances)
            if (p->instanceToken == saved.token && !p->effectiveBuss() && !p->enabled(channelLock) && static_cast<int>(p->value(vcaGroup)) == group + 1)
                plan.emplace_back(p, saved.channel);
    // If another/locked track now owns a required ID, leave the current setup
    // intact rather than silently restoring a different signature.
    if (!applyIdentityBatch(plan, group)) return false;
    for (const auto& saved : history)
        for (const auto& entry : plan)
            if (entry.first->instanceToken == saved.token)
            { entry.first->setParameterFromUi("tolerance", saved.tolerance); entry.first->setParameterFromUi("followTolerance", saved.follow ? 1.0f : 0.0f); }
    history.clear(); return true;
}
bool ConsoleLinkAudioProcessor::isFollowingTolerance() const noexcept
{
    const int g = static_cast<int>(value(vcaGroup)) - 1;
    return !effectiveBuss() && enabled(followTolerance) && !enabled(channelLock) && g >= 0 && globalVca->groupMasterId[g].load() > 1;
}
float ConsoleLinkAudioProcessor::unlockedTolerance() const noexcept
{
    const int g = static_cast<int>(value(vcaGroup)) - 1;
    return !effectiveBuss() && enabled(followTolerance) && g >= 0 && globalVca->groupMasterId[g].load() > 1 ? globalVca->groupTolerance[g].load() : value(tolerance);
}
float ConsoleLinkAudioProcessor::getEffectiveTolerance() const noexcept
{
    return juce::jlimit(0.0f, 200.0f, enabled(channelLock) ? lockedTolerance.load() : unlockedTolerance());
}
bool ConsoleLinkAudioProcessor::toleranceIsBypassed() const noexcept
{
    if (enabled(toleranceBypass)) return true;
    const int g = static_cast<int>(value(vcaGroup)) - 1;
    return isFollowingTolerance() && g >= 0 && globalVca->groupToleranceBypass[g].load();
}
bool ConsoleLinkAudioProcessor::getAnalogActive() const noexcept
{
    if (effectiveBuss()) return enabled(analog);
    const int group = juce::jlimit(0,8,static_cast<int>(value(vcaGroup))) - 1;
    if (group >= 0 && globalVca->groupMasterId[group].load(std::memory_order_acquire) > 1)
        return globalVca->groupAnalog[group].load() && !enabled(analogExclude);
    return enabled(analog);
}
void ConsoleLinkAudioProcessor::toggleAnalogFromUi()
{
    const int group = juce::jlimit(0,8,static_cast<int>(value(vcaGroup))) - 1;
    if (!effectiveBuss() && group >= 0 && globalVca->groupMasterId[group].load() > 1)
        setParameterFromUi("analogExclude",enabled(analogExclude) ? 0.0f : 1.0f);
    else setParameterFromUi("analog",enabled(analog) ? 0.0f : 1.0f);
}
void ConsoleLinkAudioProcessor::advanceAnalog() noexcept
{
    const auto& frame = analogDrift.advance();
    const float mix = analogMix.getNextValue();
    const float width = analogWidth.getNextValue();
    for (size_t i=0;i<3;++i)
    {
        const float common = 0.5f * (frame[0][i] + frame[1][i]);
        const float difference = 0.5f * width * (frame[0][i] - frame[1][i]);
        analogFrame[0][i] = mix * (common + difference);
        analogFrame[1][i] = mix * (common - difference);
    }
}
bool ConsoleLinkAudioProcessor::hasDuplicateChannelId() const noexcept
{
    const int g = static_cast<int>(value(vcaGroup)) - 1, id = juce::jlimit(1, 64, static_cast<int>(value(channelId))) - 1;
    return !effectiveBuss() && g >= 0 && globalVca->idUsers[static_cast<size_t>(g)][static_cast<size_t>(id)].load() > 1;
}
juce::String ConsoleLinkAudioProcessor::getLinkStatus() const
{
    if (hasPendingLatencyChange()) return "PDC CHANGE PENDING";
    if (!effectiveBuss() && enabled(bypassAll)) return "BYPASSED";
    const int g = static_cast<int>(value(vcaGroup)) - 1;
    if (g < 0) return idsFull.load() ? "GROUP FULL / LOCAL" : "LOCAL / NO GROUP";
    if (effectiveBuss()) return hasMasterConflict() ? "CONFLICT" : "LINKED: " + juce::String(getLinkedChannelCount()) + " CH";
    juce::String status;
    if (globalVca->groupMasterId[g].load() <= 1) status = "NO BUSS";
    else if (globalVca->groupBypass[g].load()) status = "BYPASSED";
    else if (globalVca->groupHostBypassed[g].load()) status = "BUSS BYPASS";
    else status = "LINKED";
    if (enabled(channelLock)) status += " / LOCKED";
    if (hasDuplicateChannelId()) status += " / ID DUP";
    if (idsFull.load()) status += " / IDS FULL";
    return status;
}
bool ConsoleLinkAudioProcessor::isBusesLayoutSupported(const BusesLayout& layout) const
{
    const auto output = layout.getMainOutputChannelSet();
    return (output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo())
        && output == layout.getMainInputChannelSet();
}
void ConsoleLinkAudioProcessor::HighPass::configure(double hz, double sr) noexcept
{
    const double t = std::tan(juce::MathConstants<double>::pi * juce::jmin(hz, sr * 0.45) / sr);
    b = static_cast<float>(1.0 / (1.0 + t)); a = static_cast<float>((t - 1.0) / (t + 1.0)); x1 = y1 = 0;
}
float ConsoleLinkAudioProcessor::HighPass::tick(float x) noexcept
{
    const float y = b * (x - x1) - a * y1; x1 = x; y1 = y; return y;
}
float ConsoleLinkAudioProcessor::Voice::tick(float x) noexcept
{
    if (identity) { low.x1 = low.y1 = high.x1 = high.y1 = 0; return x; }
    x += lowDelta * low.lowpass(x);
    x += highDelta * (x - high.lowpass(x));
    return x * gain;
}
float ConsoleLinkAudioProcessor::Voice::tickAnalog(float x,float tolerance,const std::array<float,3>& drift) noexcept
{
    const float lowBand = low.lowpass(x);
    const float lowStage = x + lowDelta * lowBand;
    const float highBand = lowStage - high.lowpass(lowStage);
    const float base = (lowStage + highDelta * highBand) * gain;
    return x + tolerance * (base - x) + drift[0] * x + drift[1] * lowBand + drift[2] * highBand;
}
void ConsoleLinkAudioProcessor::makeSignatures(double sr) noexcept
{
    juce::ignoreUnused(sr);
    for (size_t i = 0; i < signatures.size(); ++i)
    {
        // Preserve both L/R banks for legacy IDs 1..32 exactly.
        const size_t legacySeed = i >= 32 && i < 64 ? i + 32 : (i >= 64 && i < 96 ? i - 32 : i);
        uint32_t seed = 0xC01E1234u ^ (static_cast<uint32_t>(legacySeed + 1) * 0x9E3779B9u);
        const auto bipolar = [&seed]() noexcept {
            seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
            return 2.0 * static_cast<double>(seed >> 8) / 16777215.0 - 1.0;
        };
        auto& s = signatures[i];
        s.gainDb = 0.12 * bipolar(); s.lowDb = 0.16 * bipolar(); s.highDb = 0.16 * bipolar();
        // Independent, bounded R/C perturbations of the same two nominal stages.
        const double rLow = 1 + 0.005 * bipolar(), cLow = 1 + 0.01 * bipolar();
        const double rHigh = 1 + 0.005 * bipolar(), cHigh = 1 + 0.01 * bipolar();
        s.lowHz = 120.0 / (rLow * cLow); s.highHz = 6500.0 / (rHigh * cHigh);
    }
}
void ConsoleLinkAudioProcessor::selectVoices(int id, bool link, float amount, bool initialise) noexcept
{
    previousVoices = voices;
    activeId = id; activeLink = link; activeTolerance = amount; activeSpread = value(stereoDifference);
    const double scale = static_cast<double>(amount) * 0.01;
    for (size_t c = 0; c < voices.size(); ++c)
    {
        const auto& base = signatures[static_cast<size_t>(id - 1)];
        const auto& variation = signatures[static_cast<size_t>(id - 1 + 64)];
        // Stereo sides share a nominal circuit; limit mismatch to 25% of the
        // independent signature range. LINK uses exactly the same circuit.
        const double width = c == 1 && !link ? 0.25 * value(stereoDifference) / 100.0 : 0;
        const auto blend = [width](double a, double b) { return a + width * (b - a); };
        auto& v = voices[c];
        v.gain = static_cast<float>(std::pow(10.0, blend(base.gainDb, variation.gainDb) * scale / 20));
        v.lowDelta = static_cast<float>(std::pow(10.0, blend(base.lowDb, variation.lowDb) * scale / 20) - 1);
        v.highDelta = static_cast<float>(std::pow(10.0, blend(base.highDb, variation.highDb) * scale / 20) - 1);
        const auto configure = [this, scale](ShelfPole& pole, double hz, double nominal) {
            hz = nominal + scale * (hz - nominal);
            const double t = std::tan(juce::MathConstants<double>::pi * juce::jmin(hz, preparedSampleRate * 0.45) / preparedSampleRate);
            pole.b = static_cast<float>(t / (1 + t)); pole.a = static_cast<float>((t - 1) / (t + 1));
        };
        configure(v.low, blend(base.lowHz, variation.lowHz), 120);
        configure(v.high, blend(base.highHz, variation.highHz), 6500);
        v.identity = amount == 0;
        if (initialise) v.low.x1 = v.low.y1 = v.high.x1 = v.high.y1 = 0;
    }
    if (initialise) { previousVoices = voices; signatureMix.setCurrentAndTargetValue(1); }
    else { signatureMix.setCurrentAndTargetValue(0); signatureMix.setTargetValue(1); }
}
void ConsoleLinkAudioProcessor::updateTargets(bool initialise) noexcept
{
    const bool isBuss = effectiveBuss();
    const int group = juce::jlimit(0, 8, static_cast<int>(value(vcaGroup))) - 1;
    bool bypass = false;
    if (group >= 0)
    {
        const auto owner = globalVca->groupMasterId[group].load(std::memory_order_acquire);
        if (owner > 1)
        {
            bypass = globalVca->groupBypass[group].load(std::memory_order_acquire);
        }
    }
    if (isBuss && ownedGroup.load(std::memory_order_acquire) != group) bypass = false;
    bypass = bypass || enabled(bypassAll);
    const auto target = [initialise](Smooth& smooth, float v) {
        if (initialise) smooth.setCurrentAndTargetValue(v); else smooth.setTargetValue(v);
    };
    target(trimGain, juce::Decibels::decibelsToGain(value(localTrim)));
    target(outputGain, juce::Decibels::decibelsToGain(value(postTrim)));
    target(wetMix, bypass ? 0.0f : 1.0f);
    target(polarity, !isBuss && enabled(phaseInvert) ? -1.0f : 1.0f);
    target(monoMix, isBuss && enabled(mono) ? 1.0f : 0.0f);
    target(deltaMix, enabled(delta) ? 1.0f : 0.0f);
    target(hpfMix, 0.0f); // Legacy parameter retained only for session compatibility.
    target(slewMix, enabled(slew) ? 1.0f : 0.0f);
    target(crossMix, enabled(crosstalk) ? 1.0f : 0.0f);
    target(toleranceMix, toleranceIsBypassed() ? 0.0f : 1.0f);
    target(matchMix, enabled(autoLevel) ? 1.0f : 0.0f);
    target(analogMix, !isBuss && getAnalogActive() ? 1.0f : 0.0f);
    target(analogWidth, value(stereoDifference) * 0.01f);
}
void ConsoleLinkAudioProcessor::prepareToPlay(double sampleRate, int nominalBlockSize)
{
    const double sr = juce::jmax(1.0, sampleRate);
    scopeBaseStride = juce::jmax(1, static_cast<int>(sr / 6000.0)); scopeCountdown = 0;
    dspSleeping = bypassMetersDormant = false; warmupSamples = 0;
    heat.prepare(sr); heatActivity.store(0);
    analogDrift.reset(sr,static_cast<int>(value(channelId)),static_cast<int>(value(vcaGroup)));
    analogIdentity = static_cast<int>(value(channelId)) + 64 * static_cast<int>(value(vcaGroup));
    analogFrame = {}; analogMix.reset(sr,0.01); analogWidth.reset(sr,0.01);
    transportRunning.store(false); updateLatency(); maximumBlockMs.store(static_cast<float>(1000.0 * nominalBlockSize / sr));
    if (sr != preparedSampleRate) { preparedSampleRate = sr; makeSignatures(sr); }
    for (auto& lane : lanes)
    {
        lane.dc.configure(10, sr); lane.cross.configure(1800, sr);
        lane.low = lane.high = 0;
    }
    hfPole = static_cast<float>(std::exp(-2 * juce::MathConstants<double>::pi * 14000 / sr));
    // A full-scale HF ramp needs 34.722 microseconds to move one unit (0.6 FS at 48k).
    constexpr double slewTimeUs = 34.7222222222;
    maxHighStep = static_cast<float>(1.0 / (sr * slewTimeUs * 1.0e-6));
    trimGain.reset(sr, 0.018); outputGain.reset(sr, 0.018);
    for (auto* s : { &wetMix, &polarity, &monoMix, &deltaMix, &hpfMix, &slewMix, &crossMix, &signatureMix, &toleranceMix, &matchMix }) s->reset(sr, 0.005);
    matchGain.reset(sr, 0.1); matchGain.setCurrentAndTargetValue(1); matchReference = matchProcessed = 0;
    activeMode = effectiveBuss() ? 1 : 0;
    firstBlock = true;
    selectVoices(juce::jlimit(1, 64, static_cast<int>(value(channelId))), enabled(lrLink), getEffectiveTolerance(), true);
    hostBypassed.store(false, std::memory_order_release); syncVca(); updateTargets(true);
    correlationL = correlationR = correlationCross = 0; meterCorrelation.store(1);
    meterEnergy.fill(0); meterPole = std::exp(-1.0 / (0.300 * sr));
    for (auto& m : meterRms) m.store(0);
    for (auto& m : meterPeak) m.store(0);
    for (auto& c : meterClip) c.store(false);
    resamplingWasActive = false; configureResampling(getEffectiveQuality() > 0);
    updateLatency();
}
void ConsoleLinkAudioProcessor::clearExtraOutputs(juce::AudioBuffer<float>& buffer) const noexcept
{
    for (int c = getTotalNumInputChannels(); c < buffer.getNumChannels(); ++c) buffer.clear(c, 0, buffer.getNumSamples());
}
void ConsoleLinkAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    bool playing = false;
    if (auto* playhead = getPlayHead()) if (auto position = playhead->getPosition()) playing = position->getIsPlaying();
    transportRunning.store(playing); updateLatency();
    maximumBlockMs.store(juce::jmax(maximumBlockMs.load(), static_cast<float>(1000.0 * buffer.getNumSamples() / juce::jmax(1.0, preparedSampleRate))));
    const bool resumed = hostBypassed.exchange(false, std::memory_order_acq_rel);
    syncVca();
    if (resumed) wetMix.setCurrentAndTargetValue(0);
    clearExtraOutputs(buffer);
    const int channels = juce::jmin(2, juce::jmin(getTotalNumInputChannels(), buffer.getNumChannels()));
    if (channels == 0) return;
    const bool isBuss = effectiveBuss();
    const int quality = getEffectiveQuality();
    const bool resampling = isBuss && quality > 0;
    configureResampling(resampling);
    const int id = juce::jlimit(1, 64, static_cast<int>(value(channelId)));
    const float amount = getEffectiveTolerance();
    const bool link = enabled(lrLink);
    if (!signatureMix.isSmoothing() && (activeId != id || activeLink != link || std::abs(activeTolerance - amount) >= 0.05f || activeSpread != value(stereoDifference)))
        selectVoices(id, link, amount, firstBlock);
    if (activeMode != static_cast<int>(isBuss))
    {
        activeMode = static_cast<int>(isBuss);
        wetMix.setCurrentAndTargetValue(0); // Fade the new mode in, never hard-switch the output.
    }
    updateTargets(firstBlock);
    firstBlock = false;
    if (!wetMix.isSmoothing() && wetMix.getCurrentValue() == 0)
    {
        dspSleeping = true; warmupSamples = 0; heatActivity.store(0);
        const int count = buffer.getNumSamples();
        for (auto* smooth : { &trimGain, &outputGain, &polarity, &monoMix, &deltaMix, &hpfMix, &slewMix, &crossMix, &signatureMix, &toleranceMix, &matchMix, &matchGain, &analogMix, &analogWidth }) smooth->skip(count);
        // Optional resampling must retain the host's PDC even while bypassed.
        if (resampling)
            for (int n = 0; n < count; ++n)
            {
                for (int c = 0; c < channels; ++c) buffer.setSample(c, n, delayDry(c, buffer.getSample(c, n)));
                dryPosition = (dryPosition + 1) % FLResamplingEngine::latency;
            }
        updateBypassedMeters(buffer, channels);
        return;
    }
    if (dspSleeping) wakeDsp(resampling);
    if (!resampling || wetMix.getTargetValue() == 0) warmupSamples = 0;
    bypassMetersDormant = false;
    const int heatGroup = juce::jlimit(0, 8, static_cast<int>(value(vcaGroup))) - 1;
    const bool heatLinked = !isBuss && heatGroup >= 0 && globalVca->groupMasterId[heatGroup].load() > 1;
    const float hDrive = heatLinked ? globalVca->groupHeatDrive[heatGroup].load() : 0;
    const float hTone = heatLinked ? globalVca->groupHeatTone[heatGroup].load() : 0;
    const bool hBypass = !heatLinked || enabled(heatExclude) || enabled(bypassAll) || globalVca->groupHeatBypass[heatGroup].load();
    heat.beginBlock(hDrive, hTone, hBypass);
    const bool analogRunning = !isBuss && (analogMix.isSmoothing() || analogMix.getCurrentValue() != 0);
    const int driftIdentity = id + 64 * static_cast<int>(value(vcaGroup));
    if (driftIdentity != analogIdentity)
    {
        analogDrift.setIdentity(id,static_cast<int>(value(vcaGroup)));
        analogIdentity = driftIdentity;
    }
    auto* left = buffer.getWritePointer(0);
    auto* right = channels > 1 ? buffer.getWritePointer(1) : nullptr;
    const bool steadyChannel = !isBuss && !wetMix.isSmoothing() && wetMix.getCurrentValue() == 1
        && !trimGain.isSmoothing() && !outputGain.isSmoothing() && !polarity.isSmoothing() && !deltaMix.isSmoothing()
        && !signatureMix.isSmoothing() && signatureMix.getCurrentValue() == 1
        && !toleranceMix.isSmoothing() && !matchMix.isSmoothing() && matchMix.getCurrentValue() == 0
        && !enabled(autoLevel);
    if (steadyChannel)
    {
        const float gain = trimGain.getCurrentValue(), post = outputGain.getCurrentValue(), sign = polarity.getCurrentValue();
        const float tol = toleranceMix.getCurrentValue(), difference = deltaMix.getCurrentValue();
        const auto channelSample = [&](int c, float input) noexcept {
            const float dc = lanes[static_cast<size_t>(c)].dc.tick(input);
            auto& voice = voices[static_cast<size_t>(c)];
            const float coloured = analogRunning ? voice.tickAnalog(dc,tol,analogFrame[static_cast<size_t>(c)])
                                                : dc + tol * (voice.tick(dc) - dc);
            const float processed = heat.tick(c, coloured * gain) * sign * post - difference * input;
            return input + (processed - input);
        };
        for (int n = 0; n < buffer.getNumSamples(); ++n)
        {
            heat.beginSample();
            if (analogRunning) advanceAnalog();
            left[n] = channelSample(0, left[n]);
            if (right != nullptr) right[n] = channelSample(1, right[n]);
        }
        // Inactive controls still advance; comparison-level tracking warms up
        // only when requested, rather than consuming cycles on every track.
        const int count = buffer.getNumSamples();
        monoMix.skip(count); hpfMix.skip(count); slewMix.skip(count); crossMix.skip(count); matchGain.skip(count);
        matchReference = matchProcessed = 0;
    }
    else
    {
    for (int n = 0; n < buffer.getNumSamples(); ++n)
    {
        const float input[2] { left[n], right != nullptr ? right[n] : left[n] };
        float wet[2] {};
        if (!isBuss) heat.beginSample();
        if (analogRunning) advanceAnalog();
        const float gain = trimGain.getNextValue(), post = outputGain.getNextValue();
        const float mix = warmupSamples > 0 ? (--warmupSamples, 0.0f) : wetMix.getNextValue();
        const float sign = polarity.getNextValue(), mon = monoMix.getNextValue();
        const float difference = deltaMix.getNextValue(), hp = hpfMix.getNextValue();
        const float sl = slewMix.getNextValue(), cr = crossMix.getNextValue(), sig = signatureMix.getNextValue();
        const float tol = toleranceMix.getNextValue(), matching = matchMix.getNextValue(), correction = matchGain.getNextValue();
        float referenceEnergy = 0, processedEnergy = 0;
        for (int c = 0; c < channels; ++c)
        {
            auto& lane = lanes[static_cast<size_t>(c)];
            if (!isBuss)
            {
                const float dc = lane.dc.tick(input[c]);
                float processed;
                if (analogRunning)
                {
                    processed = voices[static_cast<size_t>(c)].tickAnalog(dc,tol,analogFrame[static_cast<size_t>(c)]);
                    if (sig < 1) processed = previousVoices[static_cast<size_t>(c)].tickAnalog(dc,tol,analogFrame[static_cast<size_t>(c)]) * (1-sig) + processed * sig;
                }
                else
                {
                    processed = voices[static_cast<size_t>(c)].tick(dc);
                    if (sig < 1) processed = previousVoices[static_cast<size_t>(c)].tick(dc) * (1-sig) + processed * sig;
                    processed = dc + tol * (processed - dc);
                }
                referenceEnergy += dc * dc; processedEnergy += processed * processed;
                wet[c] = heat.tick(c, processed * (1 + matching * (correction - 1)) * gain) * sign;
            }
            else
            {
                float x = input[c] * gain;
                juce::ignoreUnused(hp); // Buss HPF removed, including legacy enabled states.
                lane.low = (1 - hfPole) * x + hfPole * lane.low;
                const float high = x - lane.low;
                lane.high += juce::jlimit(-maxHighStep, maxHighStep, high - lane.high);
                wet[c] = x + sl * (lane.low + lane.high - x);
            }
        }
        if (isBuss && channels == 2)
        {
            const float crossL = lanes[0].cross.tick(wet[0]), crossR = lanes[1].cross.tick(wet[1]);
            constexpr float crossGain = 0.0039810717f;
            wet[0] += cr * crossGain * crossR; wet[1] += cr * crossGain * crossL;
            const float mid = 0.5f * (wet[0] + wet[1]);
            wet[0] += mon * (mid - wet[0]); wet[1] += mon * (mid - wet[1]);
        }
        for (int c = 0; c < channels; ++c)
        {
            const float dry = resampling ? delayDry(c, input[c]) : input[c];
            if (resampling) wet[c] = resampler.process(c, wet[c], quality - 1);
            if (isBuss)
            {
                referenceEnergy += dry * dry * gain * gain; processedEnergy += wet[c] * wet[c];
                wet[c] *= 1 + matching * (correction - 1);
            }
            const float processed = wet[c] * post - difference * dry;
            const float output = dry + mix * (processed - dry);
            if (c == 0) left[n] = output; else right[n] = output;
        }
        if (resampling) dryPosition = (dryPosition + 1) % FLResamplingEngine::latency;
        if (std::isfinite(referenceEnergy) && std::isfinite(processedEnergy))
        {
            matchReference += (1 - meterPole) * (referenceEnergy - matchReference);
            matchProcessed += (1 - meterPole) * (processedEnergy - matchProcessed);
        }
    }
    }
    if (enabled(autoLevel) && matchReference > 1e-6 && matchProcessed > 1e-6)
        matchGain.setTargetValue(juce::jlimit(0.7079458f, 1.4125376f, static_cast<float>(std::sqrt(matchReference / matchProcessed))));
    const float activity = isBuss ? 0 : heat.activity();
    const float release = static_cast<float>(std::exp(-buffer.getNumSamples() / (0.25 * juce::jmax(1.0, preparedSampleRate))));
    heatActivity.store(juce::jmax(activity, heatActivity.load() * release));
    updateOutputMeter(buffer, channels);
}
void ConsoleLinkAudioProcessor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    bool playing = false;
    if (auto* playhead = getPlayHead()) if (auto position = playhead->getPosition()) playing = position->getIsPlaying();
    transportRunning.store(playing); updateLatency();
    heatActivity.store(0);
    dspSleeping = true; warmupSamples = 0;
    hostBypassed.store(true, std::memory_order_release); syncVca(); clearExtraOutputs(buffer);
    const int channels = juce::jmin(2, juce::jmin(getTotalNumInputChannels(), buffer.getNumChannels()));
    const int quality = getEffectiveQuality();
    const bool resampling = effectiveBuss() && quality > 0;
    configureResampling(resampling);
    if (resampling)
        for (int n = 0; n < buffer.getNumSamples(); ++n)
        {
            for (int c = 0; c < channels; ++c)
            {
                const float input = buffer.getSample(c, n);
                buffer.setSample(c, n, delayDry(c, input));
            }
            dryPosition = (dryPosition + 1) % FLResamplingEngine::latency;
        }
    if (channels > 0) updateBypassedMeters(buffer, channels);
}
void ConsoleLinkAudioProcessor::wakeDsp(bool resampling) noexcept
{
    for (auto& lane : lanes)
    {
        lane.dc.x1 = lane.dc.y1 = lane.sub.x1 = lane.sub.y1 = lane.cross.x1 = lane.cross.y1 = 0;
        lane.low = lane.high = 0;
    }
    for (auto* bank : { &voices, &previousVoices }) for (auto& voice : *bank)
        voice.low.x1 = voice.low.y1 = voice.high.x1 = voice.high.y1 = 0;
    heat.prepare(juce::jmax(1.0, preparedSampleRate));
    matchReference = matchProcessed = 0; matchGain.setCurrentAndTargetValue(1);
    if (resampling) { resampler.reset(); warmupSamples = 2048; }
    else warmupSamples = 0;
    dspSleeping = false;
}
void ConsoleLinkAudioProcessor::updateBypassedMeters(const juce::AudioBuffer<float>& buffer, int channels) noexcept
{
    if (scopeViewers.load(std::memory_order_relaxed) > 0)
    {
        bypassMetersDormant = false; updateOutputMeter(buffer, channels);
    }
    else if (!bypassMetersDormant)
    {
        bypassMetersDormant = true;
        meterEnergy.fill(0); correlationL = correlationR = correlationCross = 0;
        for (auto& meter : meterRms) meter.store(0);
        for (auto& meter : meterPeak) meter.store(0);
        meterCorrelation.store(1); meterSequence.fetch_add(1);
    }
}
void ConsoleLinkAudioProcessor::updateOutputMeter(const juce::AudioBuffer<float>& buffer, int channels) noexcept
{
    const auto* l = buffer.getReadPointer(0);
    const auto* r = buffer.getReadPointer(channels > 1 ? 1 : 0);
    double energyL = meterEnergy[0], energyR = meterEnergy[1], cross = correlationCross;
    const double coefficient = 1 - meterPole;
    const float release = static_cast<float>(std::exp(-buffer.getNumSamples() / (0.180 * juce::jmax(1.0, preparedSampleRate))));
    float peakL = meterPeak[0].load() * release, peakR = meterPeak[1].load() * release;
    bool clipL = false, clipR = false;
    for (int n = 0; n < buffer.getNumSamples(); ++n)
    {
        const double a = l[n], b = r[n];
        if (std::isfinite(a) && std::isfinite(b))
        {
            energyL += coefficient * (a * a - energyL);
            energyR += coefficient * (b * b - energyR);
            cross += coefficient * (a * b - cross);
            peakL = juce::jmax(peakL, static_cast<float>(std::abs(a)));
            peakR = juce::jmax(peakR, static_cast<float>(std::abs(b)));
        }
        clipL = clipL || std::abs(a) > 1; clipR = clipR || std::abs(b) > 1;
    }
    meterEnergy[0] = correlationL = energyL; meterEnergy[1] = correlationR = energyR; correlationCross = cross;
    const double magnitude = std::sqrt(energyL * energyR);
    meterCorrelation.store(magnitude > 1e-12 ? juce::jlimit(-1.0f, 1.0f, static_cast<float>(cross / magnitude)) : 1.0f);
    meterRms[0].store(static_cast<float>(std::sqrt(juce::jmax(0.0, energyL))));
    meterRms[1].store(static_cast<float>(std::sqrt(juce::jmax(0.0, energyR))));
    meterPeak[0].store(peakL); meterPeak[1].store(peakR);
    if (clipL) meterClip[0].store(true);
    if (clipR) meterClip[1].store(true);
    const auto now = juce::Time::getMillisecondCounter();
    lastAudioTick.store(now); meterSequence.fetch_add(1);
    if (scopeViewers.load(std::memory_order_relaxed) > 0) captureScope(buffer, channels, now);
}
void ConsoleLinkAudioProcessor::captureScope(const juce::AudioBuffer<float>& buffer, int channels, uint32_t timestamp) noexcept
{
    const int count = buffer.getNumSamples();
    if (count <= 0) return;
    if (scopeCountdown >= count) { scopeCountdown -= count; return; }
    const int stride = juce::jmax(scopeBaseStride, 1 + (count - 1) / 256);
    const int start = scopeCountdown;
    const int wanted = 1 + (count - 1 - start) / stride;
    scopeCountdown = stride - 1 - ((count - 1 - start) % stride);
    int a = 0, na = 0, b = 0, nb = 0;
    scopeFifo.prepareToWrite(wanted, a, na, b, nb);
    const int written = na + nb;
    if (written == 0) return; // Drop display data rather than waiting on the UI.
    const auto* l = buffer.getReadPointer(0);
    const auto* r = buffer.getReadPointer(channels > 1 ? 1 : 0);
    for (int i = 0; i < written; ++i)
    {
        // Jitter display sampling to avoid a fixed stride repeatedly hitting waveform zeroes.
        scopeRandom ^= scopeRandom << 13; scopeRandom ^= scopeRandom >> 17; scopeRandom ^= scopeRandom << 5;
        const int offset = static_cast<int>(scopeRandom % static_cast<uint32_t>(stride));
        const int base = start + (wanted - written + i) * stride;
        const int index = base + juce::jmin(offset, count - 1 - base);
        auto& point = scopeBuffer[static_cast<size_t>(i < na ? a + i : b + i - na)];
        point.left = std::isfinite(l[index]) ? l[index] : 0;
        point.right = std::isfinite(r[index]) ? r[index] : 0;
    }
    scopeFifo.finishedWrite(written); scopeLastTick.store(timestamp, std::memory_order_release);
}
int ConsoleLinkAudioProcessor::readScopeFrame(ScopeFrame& frame) noexcept
{
    // Normally all consumers are on the message thread. This also protects unusual multiple-editor hosts.
    if (scopeReadGuard.test_and_set(std::memory_order_acquire)) return 0;
    int a = 0, na = 0, b = 0, nb = 0;
    scopeFifo.prepareToRead(scopeFifo.getNumReady(), a, na, b, nb);
    const int total = na + nb, skip = juce::jmax(0, total - static_cast<int>(frame.size()));
    for (int i = skip; i < total; ++i)
        frame[static_cast<size_t>(i - skip)] = scopeBuffer[static_cast<size_t>(i < na ? a + i : b + i - na)];
    scopeFifo.finishedRead(total);
    scopeReadGuard.clear(std::memory_order_release);
    return juce::Time::getMillisecondCounter() - scopeLastTick.load(std::memory_order_acquire) > getMeterIdleThresholdMs() ? 0 : total - skip;
}
float ConsoleLinkAudioProcessor::getOutputRmsDb() const noexcept
{
    const float l = meterRms[0].load(), r = meterRms[1].load();
    return juce::Decibels::gainToDecibels(std::sqrt(0.5f * (l * l + r * r)), -60.0f);
}
float ConsoleLinkAudioProcessor::getOutputRmsDb(int channel) const noexcept
{
    return juce::Decibels::gainToDecibels(meterRms[static_cast<size_t>(juce::jlimit(0, 1, channel))].load(), -60.0f);
}
float ConsoleLinkAudioProcessor::getOutputPeakDb(int channel) const noexcept
{
    return juce::Decibels::gainToDecibels(meterPeak[static_cast<size_t>(juce::jlimit(0, 1, channel))].load(), -60.0f);
}
float ConsoleLinkAudioProcessor::getHeatActivity() const
{
    if (!effectiveBuss())
        return juce::Time::getMillisecondCounter() - lastAudioTick.load() > getMeterIdleThresholdMs() ? 0.0f : heatActivity.load();
    const int group = static_cast<int>(value(vcaGroup));
    if (group == 0 || hasMasterConflict()) return 0;
    // UI-only aggregation. The audio thread never locks the instance registry.
    const juce::ScopedLock lock(globalVca->registryMutex);
    float energy = 0; int count = 0;
    for (auto* p : globalVca->instances)
        if (!p->effectiveBuss() && static_cast<int>(p->value(vcaGroup)) == group)
        { const float a = juce::Time::getMillisecondCounter() - p->lastAudioTick.load() > p->getMeterIdleThresholdMs() ? 0.0f : p->heatActivity.load(); energy += a * a; ++count; }
    return count > 0 ? std::sqrt(energy / static_cast<float>(count)) : 0;
}
bool ConsoleLinkAudioProcessor::hasOutputClipped(int channel) const noexcept
{
    return channel < 0 ? meterClip[0].load() || meterClip[1].load() : meterClip[static_cast<size_t>(juce::jlimit(0, 1, channel))].load();
}
void ConsoleLinkAudioProcessor::resetOutputClip(int channel) noexcept
{
    if (channel < 0) { for (auto& clip : meterClip) clip.store(false); }
    else meterClip[static_cast<size_t>(juce::jlimit(0, 1, channel))].store(false);
}
void ConsoleLinkAudioProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    auto state = apvts.copyState();
    // A save may precede the message-thread publication of a newly reserved ID.
    state.getChildWithProperty("id", "channelId").setProperty("value", value(channelId), nullptr);
    state.getChildWithProperty("id", "vcaGroup").setProperty("value", value(vcaGroup), nullptr);
    if (auto xml = state.createXml())
    {
        xml->setAttribute("version", 1); xml->setAttribute("soundRevision", 7); xml->setAttribute("editorWidth", getEditorWidth()); xml->setAttribute("editorDesignWidth", 420); xml->setAttribute("editorDefaultWidth", 300); xml->setAttribute("lockedTolerance", static_cast<double>(lockedTolerance.load())); copyXmlToBinary(*xml, destination);
    }
}
void ConsoleLinkAudioProcessor::setStateInformation(const void* data, int bytes)
{
    if (auto xml = getXmlFromBinary(data, bytes))
        if (xml->hasTagName(apvts.state.getType()))
        {
            restoring.store(true, std::memory_order_release);
            const int oldDesign = juce::jmax(1, xml->getIntAttribute("editorDesignWidth", 260));
            const int storedWidth = xml->hasAttribute("editorWidth") ? juce::roundToInt(xml->getIntAttribute("editorWidth") * 420.0 / oldDesign) : 300;
            const bool previousFactorySize = !xml->hasAttribute("editorDefaultWidth") && storedWidth == 480;
            setEditorWidth(previousFactorySize ? 300 : storedWidth);
            auto tree = juce::ValueTree::fromXml(*xml);
            for (const char* removed : { "globalDrive", "autoComp", "vcaScale", "heatAutoGain" })
            {
                const auto child = tree.getChildWithProperty("id", removed);
                if (child.isValid()) tree.removeChild(child, nullptr);
            }
            lockedTolerance.store(static_cast<float>(xml->getDoubleAttribute("lockedTolerance", static_cast<double>(tree.getChildWithProperty("id", "tolerance").getProperty("value", 100)))));
            // Old six-parameter sessions receive the new parameters' factory defaults.
            for (size_t i = bypassAll; i < ids.size(); ++i)
                if (!tree.getChildWithProperty("id", ids[i]).isValid())
                {
                    auto* parameter = apvts.getParameter(ids[i]);
                    parameter->setValueNotifyingHost(i == followTolerance ? 0.0f : parameter->getDefaultValue());
                }
            apvts.replaceState(tree);
            for (size_t i = 0; i < ids.size(); ++i) values[i].store(apvts.getRawParameterValue(ids[i])->load(), std::memory_order_relaxed);
            restoring.store(false, std::memory_order_release); updateLatency(); syncVca();
            publishResolvedIdentity();
        }
}
juce::AudioProcessorEditor* ConsoleLinkAudioProcessor::createEditor() { return new ConsoleLinkAudioProcessorEditor(*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ConsoleLinkAudioProcessor(); }
