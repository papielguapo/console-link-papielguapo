#include "PluginProcessor.h"
void runAnalogChecks();
void analogBenchmark();
void writeAnalogOffReference(const juce::String&);
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <chrono>
#include <iomanip>
namespace
{
void check(bool result, const char* message) { if (!result) throw std::runtime_error(message); }
void set(ConsoleLinkAudioProcessor& p, const char* id, float value)
{
    auto* param = p.apvts.getParameter(id); check(param != nullptr, "parameter exists");
    param->setValueNotifyingHost(param->convertTo0to1(value));
}
void run(ConsoleLinkAudioProcessor& p, juce::AudioBuffer<float>& b) { juce::MidiBuffer midi; p.processBlock(b, midi); }
void impulse(juce::AudioBuffer<float>& b)
{
    b.clear(); if (b.getNumSamples() > 0) for (int c = 0; c < b.getNumChannels(); ++c) b.setSample(c, 0, 0.01f);
}
void cleanBuss(ConsoleLinkAudioProcessor& p)
{
    set(p, "mode", 1); set(p, "hpf22", 0); set(p, "slew", 0); set(p, "crosstalk", 0);
}
void registration()
{
    juce::SharedResourcePointer<GlobalVcaState> global;
    {
        ConsoleLinkAudioProcessor channel, master;
        set(channel, "vcaGroup", 1); set(master, "mode", 1); set(master, "vcaGroup", 1);
        set(master, "globalTolerance", 60); set(master, "bypassAll", 1);
        check(global->activeSlaves[0].load() == 1 && global->groupTolerance[0].load() == 60 && global->groupBypass[0].load(), "group publication before audio");
        {
            ConsoleLinkAudioProcessor rival; set(rival, "mode", 1); set(rival, "globalTolerance", 33); set(rival, "vcaGroup", 1);
            check(rival.hasMasterConflict() && global->groupTolerance[0].load() == 60, "conflicting master cannot overwrite");
            set(rival, "vcaGroup", 2); set(rival, "vcaGroup", 1);
            check(global->groupTolerance[0].load() == 60, "conflicting cleanup preserves owner");
            set(master, "vcaGroup", 2);
            check(global->groupMasterId[0].load() == 0 && !global->groupBypass[0].load(), "move releases old group");
            rival.prepareToPlay(48000, 512);
            check(!rival.hasMasterConflict() && global->groupTolerance[0].load() == 33, "vacant owner takeover");
            juce::AudioBuffer<float> audio(2, 512); impulse(audio); juce::MidiBuffer midi;
            rival.processBlockBypassed(audio, midi);
            check(audio.getSample(0, 0) == 0.01f && global->groupHostBypassed[0].load() && global->groupHeatBypass[0].load(), "host bypass neutralises group processing");
            set(rival, "heatDrive", 6); check(global->groupHeatBypass[0].load(), "host bypass survives automation");
            run(rival, audio); check(!global->groupHostBypassed[0].load() && !global->groupHeatBypass[0].load(), "host resume republishes");
        }
        check(global->groupMasterId[0].load() == 0 && global->groupHeatBypass[0].load(), "destruction releases master");
        set(channel, "vcaGroup", 2); check(global->activeSlaves[0].load() == 0 && global->activeSlaves[1].load() == 1, "slave group move");
        set(channel, "mode", 1); check(global->activeSlaves[1].load() == 0, "mode change releases slave");
    }
    for (int i = 0; i < 8; ++i) check(global->activeSlaves[i].load() == 0 && global->groupMasterId[i].load() == 0, "all registrations released");
}
void stateAndFirstSample()
{
    ConsoleLinkAudioProcessor channel, master;
    set(channel, "vcaGroup", 3); set(master, "mode", 1); set(master, "vcaGroup", 3);
    set(master, "globalTolerance", 41); set(master, "heatDrive", 4);
    juce::MemoryBlock state; master.getStateInformation(state);
    auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
    check(xml != nullptr && xml->getStringAttribute("version") == "1" && xml->getIntAttribute("soundRevision") == 7, "versioned sound state");
    set(master, "vcaGroup", 0); master.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    check(channel.getEffectiveTolerance() == 41, "restored master publishes before processing");
    set(master, "bypassAll", 1); channel.prepareToPlay(48000, 512);
    juce::AudioBuffer<float> audio(2, 512); impulse(audio); run(channel, audio);
    check(audio.getSample(0, 0) == 0.01f && audio.getSample(0, 1) == 0, "restored group bypass is dry from sample zero");
    // Explicit migration of removed global gain parameters.
    for (const char* id : {"globalDrive", "autoComp", "vcaScale", "heatAutoGain"})
    { auto* child = xml->createNewChildElement("PARAM"); child->setAttribute("id", id); child->setAttribute("value", 6); }
    juce::AudioProcessor::copyXmlToBinary(*xml, state);
    master.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    for (const char* id : {"globalDrive", "autoComp", "vcaScale", "heatAutoGain"})
        check(master.apvts.getParameter(id) == nullptr && !master.apvts.state.getChildWithProperty("id", id).isValid(), "removed drive state not retained or applied");
}
void dspAndRamps()
{
    ConsoleLinkAudioProcessor p, reference;
    set(p, "lrLink", 1); set(reference, "lrLink", 1);
    set(p, "channelId", 7); set(reference, "channelId", 7);
    p.prepareToPlay(48000, 512); reference.prepareToPlay(48000, 512);
    juce::AudioBuffer<float> a(2, 512), b(2, 512); impulse(a); impulse(b); run(p, a); run(reference, b);
    for (int n = 0; n < 512; ++n) check(a.getSample(0, n) == b.getSample(0, n) && a.getSample(0, n) == a.getSample(1, n), "deterministic linked signature");
    set(p, "lrLink", 0); p.prepareToPlay(48000, 512); impulse(a); run(p, a);
    double difference = 0; for (int n = 0; n < 512; ++n) difference += std::abs(a.getSample(0, n) - a.getSample(1, n));
    check(difference > 1e-5, "unlinked R has different signature");
    set(p, "lrLink", 1); p.prepareToPlay(48000, 512); reference.prepareToPlay(48000, 512);
    a.clear(); b.clear(); run(p, a); run(reference, b);
    set(p, "phaseInvert", 1); impulse(a); impulse(b); run(p, a); run(reference, b);
    check(std::abs(a.getSample(0, 0) / b.getSample(0, 0) - (1.0f - 2.0f / 240.0f)) < 1e-5f, "polarity starts 5 ms ramp");
    check(std::abs(a.getSample(0, 300) + b.getSample(0, 300)) < 1e-8f, "polarity ramp completes");
    cleanBuss(p); set(p, "delta", 0); p.prepareToPlay(48000, 512); impulse(a); run(p, a);
    check(a.getSample(0, 0) == 0.01f, "Buss independent toggles off are transparent");
    set(p, "mono", 1); a.clear(); a.setSample(0, 300, 0.01f); run(p, a);
    check(std::abs(a.getSample(0, 300) - 0.005f) < 1e-8f && a.getSample(1, 300) == a.getSample(0, 300), "mono after 5 ms");
    set(p, "mono", 0); set(p, "delta", 1); impulse(a); run(p, a); impulse(a); run(p, a);
    check(a.getMagnitude(0, 512) < 1e-8f, "delta null for transparent Buss");
    set(p, "delta", 0);
    check(p.apvts.getParameter("globalDrive") == nullptr, "Global Drive removed from host parameter list");
    for (int i = 0; i < 100; ++i) { const float before = p.apvts.getRawParameterValue("channelId")->load(); p.randomiseChannelId(); check(p.apvts.getRawParameterValue("channelId")->load() != before, "RND chooses different ID"); }
}
void frequencyAndMeter()
{
    ConsoleLinkAudioProcessor p; cleanBuss(p); set(p, "crosstalk", 1);
    juce::AudioBuffer<float> b(2, 256);
    for (double sr : { 44100.0, 48000.0, 96000.0 })
    {
        for (double hz : { 50.0, 10000.0 })
        {
            p.prepareToPlay(sr, 256); double energyL = 0, energyR = 0; int sample = 0;
            for (int block = 0; block < 800; ++block)
            {
                for (int n = 0; n < 256; ++n, ++sample) { b.setSample(0, n, 0.1f * static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * hz * sample / sr))); b.setSample(1, n, 0); }
                run(p, b);
                if (block > 400) for (int n = 0; n < 256; ++n) { energyL += std::pow(b.getSample(0, n), 2); energyR += std::pow(b.getSample(1, n), 2); }
            }
            const double ratio = std::sqrt(energyR / energyL);
            check(hz < 100 ? ratio < 0.00015 : ratio > 0.0038 && ratio < 0.0040, "frequency-shaped crosstalk");
        }
    }
    set(p, "crosstalk", 0); p.prepareToPlay(48000, 256); int sample = 0;
    for (int block = 0; block < 1000; ++block)
    {
        for (int n = 0; n < 256; ++n, ++sample) { const float x = 0.17803894f * static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * 1000 * sample / 48000)); b.setSample(0, n, x); b.setSample(1, n, x); }
        run(p, b);
    }
    check(std::abs(p.getOutputRmsDb() + 18) < 0.01f && !p.hasOutputClipped(), "RMS -18 dBFS calibration");
    b.clear(); b.setSample(0, 0, 1.01f); run(p, b); check(p.hasOutputClipped(), "peak > 0 dBFS latched");
    b.clear(); run(p, b); check(p.hasOutputClipped(), "clip remains latched"); p.resetOutputClip(); check(!p.hasOutputClipped(), "clip reset");
}
void trimAndBypassRamps()
{
    ConsoleLinkAudioProcessor master, channel, reference;
    set(master, "mode", 1); set(master, "vcaGroup", 7);
    set(channel, "vcaGroup", 7); set(channel, "followTolerance", 0); set(channel, "tolerance", 0); set(reference, "tolerance", 0);
    channel.prepareToPlay(48000, 1024); reference.prepareToPlay(48000, 1024);
    juce::AudioBuffer<float> a(2, 1024), b(2, 1024); a.clear(); b.clear(); run(channel, a); run(reference, b);
    set(channel, "localTrim", 6); impulse(a); impulse(b); run(channel, a); run(reference, b);
    const float g = juce::Decibels::decibelsToGain(6.0f);
    check(std::abs(a.getSample(0, 0) / b.getSample(0, 0) - (1 + (g - 1) / 864)) < 1e-5f, "Trim starts 18 ms ramp");
    check(std::abs(a.getSample(0, 900) / b.getSample(0, 900) - g) < 1e-4f, "Trim 18 ms ramp completes");
    set(master, "bypassAll", 1);
    for (int c = 0; c < 2; ++c) for (int n = 0; n < 1024; ++n) { a.setSample(c, n, 0.01f); b.setSample(c, n, 0.01f); }
    run(channel, a); run(reference, b);
    const float start = 0.01f + (1 - 1.0f / 240) * (b.getSample(0, 0) * g - 0.01f);
    check(std::abs(a.getSample(0, 0) - start) < 1e-7f, "BYPASS ALL starts 5 ms ramp");
    check(a.getSample(0, 300) == 0.01f, "BYPASS ALL reaches exact dry in 5 ms");
}
void individualChannelBypass()
{
    juce::SharedResourcePointer<GlobalVcaState> global;
    ConsoleLinkAudioProcessor master, channel, peer;
    set(master, "mode", 1); set(master, "vcaGroup", 6); set(master, "heatDrive", 6); set(master, "heatTone", 2);
    set(channel, "vcaGroup", 6); set(peer, "vcaGroup", 6);
    set(channel, "localTrim", 6); set(channel, "postTrim", 6); set(channel, "phaseInvert", 1); set(channel, "delta", 1);
    channel.prepareToPlay(48000, 512); peer.prepareToPlay(48000, 512);
    juce::AudioBuffer<float> a(2, 512), b(2, 512);
    float dry[2][512]; int sample = 0;
    const auto fill = [&] {
        for (int n = 0; n < 512; ++n, ++sample)
            for (int c = 0; c < 2; ++c)
            {
                dry[c][n] = (c == 0 ? 0.1f : 0.05f) * static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * 1000 * sample / 48000));
                a.setSample(c, n, dry[c][n]); b.setSample(c, n, dry[c][n]);
            }
    };
    for (int block = 0; block < 32; ++block) { fill(); run(channel, a); run(peer, b); }
    set(channel, "bypassAll", 1); fill(); run(channel, a); run(peer, b);
    check(std::abs(a.getSample(0, 0) - dry[0][0]) > 1e-4f, "local bypass starts a ramp rather than a hard switch");
    double peerDifference = 0;
    for (int c = 0; c < 2; ++c) for (int n = 240; n < 512; ++n)
    {
        check(a.getSample(c, n) == dry[c][n], "local bypass reaches exact original dry after 5 ms, including Trim/HEAT/polarity/Delta");
        peerDifference += std::abs(b.getSample(c, n) - dry[c][n]);
    }
    check(peerDifference > 0.01 && peer.getHeatActivity() > 0, "peer Channel continues processing HEAT");
    check(!global->groupBypass[5].load() && !global->groupHeatBypass[5].load(), "local bypass never publishes group bypass");
    check(channel.getLinkStatus() == "BYPASSED", "local bypass status visible");
    juce::MemoryBlock state; channel.getStateInformation(state); set(channel, "bypassAll", 0);
    channel.setStateInformation(state.getData(), static_cast<int>(state.getSize())); channel.prepareToPlay(48000, 512);
    fill(); run(channel, a);
    for (int c = 0; c < 2; ++c) for (int n = 0; n < 512; ++n) check(a.getSample(c, n) == dry[c][n], "saved Channel bypass dry from first sample");
    set(channel, "vcaGroup", 0); channel.prepareToPlay(48000, 512); fill(); run(channel, a);
    for (int c = 0; c < 2; ++c) for (int n = 0; n < 512; ++n) check(a.getSample(c, n) == dry[c][n], "individual bypass works with VCA Off");
}
void outputTrimPlacementAndMetering()
{
    ConsoleLinkAudioProcessor master, channel, reference;
    set(master, "mode", 1); set(master, "vcaGroup", 8); set(master, "heatDrive", 10); set(master, "heatTone", 4);
    for (auto* p : {&channel, &reference}) { set(*p, "vcaGroup", 8); set(*p, "followTolerance", 0); set(*p, "tolerance", 0); }
    set(channel, "postTrim", 6);
    channel.prepareToPlay(48000, 512); reference.prepareToPlay(48000, 512);
    juce::AudioBuffer<float> a(2, 512), b(2, 512); int sample = 0;
    const auto fill = [&] {
        for (int n = 0; n < 512; ++n, ++sample) for (int c = 0; c < 2; ++c)
        {
            const float x = (c == 0 ? 0.25f : 0.125f) * static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * 1000 * sample / 48000));
            a.setSample(c, n, x); b.setSample(c, n, x);
        }
    };
    for (int i = 0; i < 100; ++i) { fill(); run(channel, a); run(reference, b); }
    const float gain = juce::Decibels::decibelsToGain(6.0f);
    for (int c = 0; c < 2; ++c) for (int n = 0; n < 512; ++n)
        check(std::abs(a.getSample(c, n) - gain * b.getSample(c, n)) < 3e-7f, "output Trim follows HEAT without changing saturation");
    for (int c = 0; c < 2; ++c)
    {
        check(std::abs(channel.getOutputRmsDb(c) - reference.getOutputRmsDb(c) - 6) < 0.03f, "RMS L/R measured after fader");
        check(std::abs(channel.getOutputPeakDb(c) - reference.getOutputPeakDb(c) - 6) < 0.01f, "peak L/R measured after fader");
    }
    check(std::abs(channel.getStereoCorrelation() - reference.getStereoCorrelation()) < 1e-5f, "common output gain preserves correlation");
    set(channel, "postTrim", 0); set(channel, "localTrim", 6);
    for (int i = 0; i < 20; ++i) { fill(); run(channel, a); run(reference, b); }
    double difference = 0;
    for (int n = 0; n < 512; ++n) difference += std::abs(a.getSample(0, n) - gain * b.getSample(0, n));
    check(difference > 1e-5, "Preamp remains before nonlinear HEAT");

    ConsoleLinkAudioProcessor buss; cleanBuss(buss); buss.prepareToPlay(48000, 1024);
    juce::AudioBuffer<float> audio(2, 1024);
    const auto constant = [&] { for (int n = 0; n < 1024; ++n) { audio.setSample(0, n, 0.1f); audio.setSample(1, n, 0.1f); } };
    constant(); run(buss, audio); // Initial block establishes the restored value; subsequent automation ramps.
    set(buss, "postTrim", 6); constant(); run(buss, audio);
    // JUCE floors seconds * sampleRate; floating-point conversion may produce 863 or 864 steps.
    check(std::abs(audio.getSample(0, 0) - 0.1f * (1 + (gain - 1) / 864)) < 3e-7f, "output Trim starts 18 ms ramp");
    check(std::abs(audio.getSample(0, 900) - 0.1f * gain) < 1e-7f, "Buss output Trim settles");
    set(buss, "delta", 1); constant(); run(buss, audio);
    check(std::abs(audio.getSample(0, 900) - 0.1f * (gain - 1)) < 1e-7f, "Delta compares final trimmed wet with original dry");
    set(buss, "delta", 0); set(buss, "postTrim", 12); constant(); run(buss, audio); buss.resetOutputClip();
    for (int n = 0; n < 1024; ++n) { audio.setSample(0, n, 0.4f); audio.setSample(1, n, 0.1f); }
    run(buss, audio);
    check(buss.getOutputPeakDb(0) > 0 && buss.getOutputPeakDb(1) < 0 && buss.hasOutputClipped(0) && !buss.hasOutputClipped(1), "independent post-fader L/R clip detection at 0 dBFS");
    auto legacy = buss.apvts.copyState(); legacy.removeChild(legacy.getChildWithProperty("id", "postTrim"), nullptr);
    auto xml = legacy.createXml(); xml->setAttribute("editorWidth", 130);
    juce::MemoryBlock state; juce::AudioProcessor::copyXmlToBinary(*xml, state);
    set(buss, "postTrim", 7); buss.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    check(buss.apvts.getRawParameterValue("postTrim")->load() == 0, "legacy states load output Trim at unity");
    check(buss.getEditorWidth() == 210, "legacy zoom preserves original panel scale at design width 420");
}
void sleepingBypassAndWake()
{
    ConsoleLinkAudioProcessor p; set(p, "localTrim", 24); set(p, "tolerance", 200); p.prepareToPlay(48000, 512);
    juce::AudioBuffer<float> audio(2, 512);
    for (int n = 0; n < 512; ++n) { audio.setSample(0, n, 0.3f * static_cast<float>(std::sin(0.13 * n))); audio.setSample(1, n, 0.1f); }
    run(p, audio); set(p, "bypassAll", 1);
    for (int block = 0; block < 4; ++block)
    {
        for (int n = 0; n < 512; ++n) { audio.setSample(0, n, 0.2f); audio.setSample(1, n, -0.1f); }
        run(p, audio);
        if (block > 0) for (int n = 0; n < 512; ++n) check(audio.getSample(0, n) == 0.2f && audio.getSample(1, n) == -0.1f, "sleeping bypass is exact passthrough");
    }
    check(p.getOutputRmsDb() == -60 && p.getOutputPeakDb(0) == -60, "closed bypass sleeps meters as well as DSP");
    set(p, "localTrim", -24); set(p, "postTrim", 12); set(p, "phaseInvert", 1); set(p, "delta", 1);
    for (int block = 0; block < 20; ++block) { audio.clear(); run(p, audio); }
    set(p, "bypassAll", 0);
    for (int block = 0; block < 4; ++block)
    {
        audio.clear(); run(p, audio);
        check(audio.getMagnitude(0, 0, 512) < 1e-6f && audio.getMagnitude(1, 0, 512) < 1e-6f, "wake clears stale filter/HEAT history");
    }
    set(p, "bypassAll", 1); p.addScopeViewer();
    for (int block = 0; block < 2; ++block)
    {
        for (int n = 0; n < 512; ++n) { audio.setSample(0, n, 0.2f); audio.setSample(1, n, -0.1f); }
        run(p, audio); ConsoleLinkAudioProcessor::ScopeFrame frame; const int count = p.readScopeFrame(frame);
        if (block > 0) for (int i = 0; i < count; ++i) check(frame[static_cast<size_t>(i)].left == 0.2f && frame[static_cast<size_t>(i)].right == -0.1f, "open bypass scope shows actual dry output");
    }
    check(p.getOutputRmsDb() > -60, "open bypass meters continue monitoring passthrough"); p.removeScopeViewer();

    ConsoleLinkAudioProcessor buss; cleanBuss(buss); set(buss, "resamplingQuality", 1); set(buss, "postTrim", 6); set(buss, "bypassAll", 1); buss.prepareToPlay(48000, 512);
    for (int block = 0; block < 20; ++block)
    {
        for (int c = 0; c < 2; ++c) for (int n = 0; n < 512; ++n) audio.setSample(c, n, 0.1f);
        run(buss, audio);
    }
    for (int n = 0; n < 512; ++n) check(audio.getSample(0, n) == 0.1f, "Buss bypass works even without a VCA group");
    check(buss.getLatencySamples() == 553, "sleeping resampling bypass retains PDC"); set(buss, "bypassAll", 0);
    for (int block = 0; block < 8; ++block)
    {
        for (int c = 0; c < 2; ++c) for (int n = 0; n < 512; ++n) audio.setSample(c, n, 0.1f);
        run(buss, audio);
        for (int n = 0; n < 512; ++n) check(audio.getSample(0, n) > 0.05f && std::isfinite(audio.getSample(0, n)), "resampling warms behind dry without a silent gap");
    }
    check(std::abs(audio.getSample(0, 511) - 0.1f * juce::Decibels::decibelsToGain(6.0f)) < 0.01f, "resampling wet restored after warmup and fade");
}
void stereoScopeCapture()
{
    ConsoleLinkAudioProcessor p, reference; cleanBuss(p); cleanBuss(reference);
    set(p, "postTrim", 6); set(reference, "postTrim", 6);
    p.prepareToPlay(48000, 256); reference.prepareToPlay(48000, 256);
    juce::AudioBuffer<float> a(2, 256), b(2, 256);
    ConsoleLinkAudioProcessor::ScopeFrame frame;
    const auto fill = [&] { for (int n = 0; n < 256; ++n) { a.setSample(0, n, 0.1f); a.setSample(1, n, -0.05f); b.setSample(0, n, 0.1f); b.setSample(1, n, -0.05f); } };
    fill(); run(p, a); run(reference, b);
    check(p.readScopeFrame(frame) == 0, "scope capture disabled without an editor/viewer");
    p.addScopeViewer(); fill(); run(p, a); run(reference, b);
    for (int c = 0; c < 2; ++c) for (int n = 0; n < 256; ++n) check(a.getSample(c, n) == b.getSample(c, n), "scope is observational and never changes audio");
    const int count = p.readScopeFrame(frame);
    check(count > 0 && count <= 256, "bounded stereo scope frame");
    const float gain = juce::Decibels::decibelsToGain(6.0f);
    for (int i = 0; i < count; ++i)
    {
        check(std::abs(frame[static_cast<size_t>(i)].left - gain * 0.1f) < 1e-7f, "scope L is captured after output fader");
        check(std::abs(frame[static_cast<size_t>(i)].right + gain * 0.05f) < 1e-7f, "scope R remains independent and preserves sign");
    }
    juce::MidiBuffer midi; fill(); p.processBlockBypassed(a, midi);
    const int bypassed = p.readScopeFrame(frame);
    check(bypassed > 0, "scope also observes host-bypassed actual output");
    for (int i = 0; i < bypassed; ++i)
        check(frame[static_cast<size_t>(i)].left == 0.1f && frame[static_cast<size_t>(i)].right == -0.05f, "host bypass scope reports dry, not pre-bypass processing");
    for (int block = 0; block < 40; ++block) { fill(); run(p, a); }
    check(p.readScopeFrame(frame) <= 256, "slow UI/full FIFO drops display data without waiting");
    p.removeScopeViewer(); (void) p.readScopeFrame(frame); fill(); run(p, a);
    check(p.readScopeFrame(frame) == 0, "scope stops collecting when viewer closes");

    ConsoleLinkAudioProcessor mono; cleanBuss(mono);
    auto layout = mono.getBusesLayout(); layout.inputBuses.set(0, juce::AudioChannelSet::mono()); layout.outputBuses.set(0, juce::AudioChannelSet::mono());
    check(mono.setBusesLayout(layout), "mono scope layout"); mono.prepareToPlay(96000, 16384); mono.addScopeViewer();
    juce::AudioBuffer<float> single(1, 16384);
    for (int n = 0; n < single.getNumSamples(); ++n) single.setSample(0, n, 0.1f * static_cast<float>(std::sin(0.13 * n)));
    run(mono, single); const int monoCount = mono.readScopeFrame(frame);
    check(monoCount > 0 && monoCount <= 256, "large blocks keep scope work bounded");
    for (int i = 0; i < monoCount; ++i) check(frame[static_cast<size_t>(i)].left == frame[static_cast<size_t>(i)].right, "mono produces a centered scope");
    mono.removeScopeViewer();

    ConsoleLinkAudioProcessor concurrent; cleanBuss(concurrent); concurrent.prepareToPlay(48000, 256); concurrent.addScopeViewer();
    std::atomic<bool> done { false }; bool valid = true;
    std::thread producer([&] {
        juce::AudioBuffer<float> audio(2, 256);
        for (int block = 0; block < 2000; ++block)
        {
            for (int n = 0; n < 256; ++n) { audio.setSample(0, n, 0.1f); audio.setSample(1, n, (block & 1) != 0 ? 0.05f : -0.05f); }
            run(concurrent, audio);
        }
        done.store(true, std::memory_order_release);
    });
    while (!done.load(std::memory_order_acquire))
    {
        const int n = concurrent.readScopeFrame(frame); valid = valid && n >= 0 && n <= 256;
        for (int i = 0; i < n; ++i)
            valid = valid && std::abs(frame[static_cast<size_t>(i)].left - 0.1f) < 1e-7f && std::abs(std::abs(frame[static_cast<size_t>(i)].right) - 0.05f) < 1e-7f;
    }
    producer.join(); concurrent.removeScopeViewer(); check(valid, "concurrent audio/UI scope exchange stays finite and bounded");
}
juce::Component* findScopeComponent(juce::Component& root)
{
    if (root.getComponentID() == "stereoScope") return &root;
    for (int i = 0; i < root.getNumChildComponents(); ++i)
        if (auto* found = findScopeComponent(*root.getChildComponent(i))) return found;
    return nullptr;
}
void scopeAudioBenchmark()
{
    std::cout << "pass,bypassed,scope_active,callback_seconds,virtual_seconds,one_core_budget_percent\n";
    double sink = 0;
    for (int pass = 0; pass < 5; ++pass) for (bool bypassed : {false, true}) for (int order = 0; order < 2; ++order)
    {
        const bool active = ((pass + order) & 1) != 0;
        ConsoleLinkAudioProcessor master, p; set(master, "mode", 1); set(master, "vcaGroup", 1);
        set(p, "channelId", 1); set(p, "vcaGroup", 1); set(p, "bypassAll", bypassed ? 1.0f : 0.0f); p.prepareToPlay(48000, 256);
        if (active) p.addScopeViewer();
        juce::AudioBuffer<float> audio(2, 256), source(2, 256); ConsoleLinkAudioProcessor::ScopeFrame frame;
        for (int n = 0; n < 256; ++n) { source.setSample(0, n, 0.1f * static_cast<float>(std::sin(0.13 * n))); source.setSample(1, n, 0.08f * static_cast<float>(std::sin(0.21 * n))); }
        for (int block = 0; block < 100; ++block) { audio.copyFrom(0, 0, source, 0, 0, 256); audio.copyFrom(1, 0, source, 1, 0, 256); run(p, audio); (void) p.readScopeFrame(frame); }
        double seconds = 0; int audioSamples = 0, nextUi = 1600;
        for (int block = 0; block < 6000; ++block)
        {
            audio.copyFrom(0, 0, source, 0, 0, 256); audio.copyFrom(1, 0, source, 1, 0, 256);
            const auto start = std::chrono::steady_clock::now(); run(p, audio);
            seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            audioSamples += 256;
            if (audioSamples >= nextUi)
            {
                const int points = p.readScopeFrame(frame);
                for (int i = 0; i < points; ++i) sink += std::abs(frame[static_cast<size_t>(i)].left) + std::abs(frame[static_cast<size_t>(i)].right);
                nextUi += 1600;
            }
        }
        if (active) p.removeScopeViewer();
        std::cout << std::setprecision(10) << pass << ',' << bypassed << ',' << active << ',' << seconds << ",32," << seconds / 32 * 100 << '\n';
    }
    check(std::isfinite(sink), "benchmark finite");
}
void removedBussHpf()
{
    ConsoleLinkAudioProcessor a, b; cleanBuss(a); cleanBuss(b);
    set(a, "hpf22", 1); a.prepareToPlay(48000, 256); b.prepareToPlay(48000, 256);
    juce::AudioBuffer<float> x(2, 256), y(2, 256);
    for (int block = 0; block < 20; ++block)
    {
        for (int c = 0; c < 2; ++c) for (int n = 0; n < 256; ++n) x.setSample(c, n, 0.1f);
        y.makeCopyOf(x); run(a, x); run(b, y);
        for (int c = 0; c < 2; ++c) for (int n = 0; n < 256; ++n)
            check(x.getSample(c, n) == y.getSample(c, n) && std::abs(x.getSample(c, n) - 0.1f) < 1e-6f, "Buss legacy HPF does not attenuate DC");
    }
}void scopeUiBenchmark()
{
    std::cout << "pass,scope_active,scale,frames,paint_seconds,ms_per_frame,one_core_budget_percent_at_30fps,trace_pixels\n";
    for (int pass = 0; pass < 3; ++pass) for (double scale : {1.0, 2.0}) for (bool active : {false, true})
    {
        ConsoleLinkAudioProcessor p; p.prepareToPlay(48000, 256);
        std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor()); auto* scope = findScopeComponent(*editor);
        check(scope != nullptr, "scope component found");
        if (active) p.addScopeViewer();
        juce::Image image(juce::Image::ARGB, juce::roundToInt(scope->getWidth() * scale), juce::roundToInt(scope->getHeight() * scale), true, juce::SoftwareImageType());
        juce::AudioBuffer<float> audio(2, 256); int sample = 0; double seconds = 0;
        for (int frame = 0; frame < 250; ++frame)
        {
            for (int block = 0; block < 6; ++block)
            {
                for (int n = 0; n < 256; ++n, ++sample) { audio.setSample(0, n, 0.1f * static_cast<float>(std::sin(0.13 * sample))); audio.setSample(1, n, 0.08f * static_cast<float>(std::sin(0.21 * sample))); }
                run(p, audio);
            }
            image.clear(image.getBounds(), juce::Colours::transparentBlack);
            juce::Graphics g(image); g.addTransform(juce::AffineTransform::scale(static_cast<float>(scale)));
            const auto start = std::chrono::steady_clock::now(); scope->paintEntireComponent(g, true);
            seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        }
        if (active) p.removeScopeViewer();
        int tracePixels = 0;
        for (int y = 0; y < image.getHeight(); ++y) for (int x = 0; x < image.getWidth(); ++x)
        {
            const auto pixel = image.getPixelAt(x, y);
            if (pixel.getRed() > 70 && static_cast<int>(pixel.getRed()) - pixel.getBlue() > 35) ++tracePixels;
        }
        if (active) check(tracePixels > 0, "scope renders actual signal points");
        std::cout << std::setprecision(10) << pass << ',' << active << ',' << scale << ",250," << seconds << ',' << seconds / 250 * 1000 << ',' << seconds / 250 * 30 * 100 << ',' << tracePixels << '\n';
    }
}
void stereoMeterAndResampling()
{
    ConsoleLinkAudioProcessor p; cleanBuss(p); p.prepareToPlay(48000, 256);
    juce::AudioBuffer<float> audio(2, 256); int sample = 0;
    for (int block = 0; block < 1000; ++block)
    {
        for (int n = 0; n < 256; ++n, ++sample)
        {
            audio.setSample(0, n, 0.17803894f * static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * 1000 * sample / 48000)));
            audio.setSample(1, n, 0);
        }
        run(p, audio);
    }
    check(std::abs(p.getOutputRmsDb(0) + 18) < 0.01f && p.getOutputRmsDb(1) == -60, "independent RMS L/R");
    audio.clear(); audio.setSample(0, 0, 1.01f); run(p, audio);
    check(p.hasOutputClipped(0) && !p.hasOutputClipped(1), "independent CLIP L/R");
    p.resetOutputClip(0); check(!p.hasOutputClipped(), "independent clip reset");
    audio.clear(); audio.setSample(1, 0, 1.01f); run(p, audio);
    check(!p.hasOutputClipped(0) && p.hasOutputClipped(1), "right clip independent");
    for (int quality = 1; quality <= 9; ++quality)
    {
        set(p, "resamplingQuality", static_cast<float>(quality));
        check(p.getLatencySamples() == 553, "resampling PDC immediate");
        p.prepareToPlay(48000, 2048);
        juce::AudioBuffer<float> impulseBuffer(2, 2048); impulse(impulseBuffer); run(p, impulseBuffer);
        int peak = 0; float magnitude = 0;
        for (int n = 0; n < 2048; ++n)
        {
            const float value = impulseBuffer.getSample(0, n);
            check(std::isfinite(value), "resampling finite");
            if (std::abs(value) > magnitude) { magnitude = std::abs(value); peak = n; }
            check(value == impulseBuffer.getSample(1, n), "resampling stereo alignment");
        }
        check(magnitude > 0.001f && std::abs(peak - 553) <= 2, "resampling impulse latency");
    }
    set(p, "vcaGroup", 4); set(p, "bypassAll", 1); p.prepareToPlay(48000, 2048);
    juce::AudioBuffer<float> bypass(2, 2048); impulse(bypass); run(p, bypass);
    check(bypass.getSample(0, 0) == 0 && bypass.getSample(0, 553) == 0.01f, "resampling bypass aligned to PDC");
    p.prepareToPlay(48000, 2048); impulse(bypass); juce::MidiBuffer midi; p.processBlockBypassed(bypass, midi);
    check(bypass.getSample(0, 553) == 0.01f, "host bypass aligned to PDC");
    set(p, "resamplingQuality", 0); check(p.getLatencySamples() == 0, "native zero latency");
    set(p, "resamplingQuality", 9); set(p, "mode", 0); check(p.getLatencySamples() == 0, "Channel always zero latency");
    p.setEditorWidth(360); juce::MemoryBlock state; p.getStateInformation(state); p.setEditorWidth(130);
    p.setStateInformation(state.getData(), static_cast<int>(state.getSize())); check(p.getEditorWidth() == 360, "editor zoom state");
    ConsoleLinkAudioProcessor independent; check(independent.apvts.getRawParameterValue("lrLink")->load() == 1, "linked L/R safe default");
}
void groupToleranceSetup()
{
    ConsoleLinkAudioProcessor master, a, b, locked;
    set(master, "mode", 1); set(master, "vcaGroup", 2); set(master, "globalTolerance", 37.5f);
    for (auto* p : {&a, &b, &locked}) { set(*p, "vcaGroup", 2); set(*p, "channelId", 8); }
    check(a.isFollowingTolerance() && a.getEffectiveTolerance() == 37.5f, "global tolerance follows before audio");
    check(!a.hasDuplicateChannelId() && !b.hasDuplicateChannelId(), "duplicate requests automatically resolved");
    set(a, "tolerance", 23); set(a, "followTolerance", 0); set(a, "localTrim", -3); set(a, "phaseInvert", 1);
    set(locked, "channelLock", 1); set(master, "globalTolerance", 71.2f);
    check(locked.getEffectiveTolerance() == 37.5f && a.getEffectiveTolerance() == 23, "locked and local tolerance protected");
    check(master.prepareGroup(), "prepare group action");
    const int aid = static_cast<int>(a.apvts.getRawParameterValue("channelId")->load()), bid = static_cast<int>(b.apvts.getRawParameterValue("channelId")->load());
    check(aid != bid && !a.hasDuplicateChannelId() && !b.hasDuplicateChannelId(), "unique IDs respect locked ID");
    check(a.isFollowingTolerance() && std::abs(a.getEffectiveTolerance() - 71.2f) < 0.001f, "prepare enables follow");
    check(a.apvts.getRawParameterValue("localTrim")->load() == -3 && a.apvts.getRawParameterValue("phaseInvert")->load() == 1, "setup preserves trim and phase");
    check(master.canUndoGroupSetup() && master.undoGroupSetup(), "group undo available");
    check(a.apvts.getRawParameterValue("channelId")->load() == 8 && a.getEffectiveTolerance() == 23 && !a.isFollowingTolerance(), "undo restores local choices");
    check(!master.canUndoGroupSetup(), "undo consumed");
    a.randomiseChannelId(); check(!a.hasDuplicateChannelId() && a.apvts.getRawParameterValue("channelId")->load() != 8, "RND chooses available ID");
    const float lockedId = locked.apvts.getRawParameterValue("channelId")->load(); locked.randomiseChannelId();
    check(locked.apvts.getRawParameterValue("channelId")->load() == lockedId, "locked RND blocked");
    locked.setEditorWidth(360); juce::MemoryBlock state; locked.getStateInformation(state);
    ConsoleLinkAudioProcessor restored; restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    check(restored.getEffectiveTolerance() == 37.5f, "locked tolerance restored");
    set(master, "bypassAll", 1); check(b.getLinkStatus().contains("BYPASSED"), "Channel reports bypass");
    set(master, "vcaGroup", 0); check(b.getLinkStatus().contains("NO BUSS"), "Channel reports missing Buss");
}
struct TestPlayHead final : juce::AudioPlayHead
{
    bool playing = true;
    juce::Optional<PositionInfo> getPosition() const override { PositionInfo p; p.setIsPlaying(playing); return p; }
};
void toleranceABAndLatencyGuard()
{
    ConsoleLinkAudioProcessor master, p, reference;
    set(master, "mode", 1); set(master, "vcaGroup", 6); set(master, "globalTolerance", 200); set(master, "toleranceBypass", 1);
    set(p, "vcaGroup", 6); set(reference, "tolerance", 0); set(p, "localTrim", 2); set(reference, "localTrim", 2);
    p.prepareToPlay(48000, 512); reference.prepareToPlay(48000, 512);
    juce::AudioBuffer<float> a(2, 512), b(2, 512); impulse(a); impulse(b); run(p, a); run(reference, b);
    for (int n = 0; n < 512; ++n) check(std::abs(a.getSample(0, n) - b.getSample(0, n)) < 1e-8f, "Tolerance A/B preserves DC and Trim");
    cleanBuss(p); set(p, "vcaGroup", 0); set(p, "resamplingQuality", 0); p.prepareToPlay(48000, 512);
    TestPlayHead playhead; p.setPlayHead(&playhead); a.clear(); run(p, a); set(p, "resamplingQuality", 9);
    check(p.hasPendingLatencyChange() && p.getLatencySamples() == 0 && p.getEffectiveQuality() == 0, "PDC change held while playing");
    playhead.playing = false; run(p, a);
    check(!p.hasPendingLatencyChange() && p.getLatencySamples() == 553 && p.getEffectiveQuality() == 9, "PDC change applies when stopped");
    p.setPlayHead(nullptr);
    cleanBuss(reference); set(reference, "localTrim", 0); reference.prepareToPlay(48000, 512);
    for (int i = 0; i < 100; ++i)
    {
        for (int n = 0; n < 512; ++n) { const float x = 0.1f * std::sin(static_cast<float>(n) * 0.1f); b.setSample(0, n, x); b.setSample(1, n, -x); }
        run(reference, b);
    }
    check(reference.getStereoCorrelation() < -0.99f, "anti-phase correlation warning");
    set(reference, "autoLevel", 1);
    for (int i = 0; i < 20; ++i) { impulse(b); run(reference, b); check(std::isfinite(b.getSample(0, 0)), "level match finite"); }
}
void stereoWidthAndLevelMatch()
{
    ConsoleLinkAudioProcessor p, reference, master;
    set(p, "channelId", 7); set(p, "lrLink", 0); set(p, "stereoDifference", 0); p.prepareToPlay(48000, 512);
    juce::AudioBuffer<float> a(2, 512), b(2, 512); impulse(a); run(p, a);
    for (int n = 0; n < 512; ++n) check(a.getSample(0, n) == a.getSample(1, n), "zero stereo difference links signatures");
    set(p, "stereoDifference", 100); p.prepareToPlay(48000, 512); impulse(a); run(p, a);
    double difference = 0; for (int n = 0; n < 512; ++n) difference += std::abs(a.getSample(0, n) - a.getSample(1, n));
    check(difference > 1e-5, "full stereo difference independent");
    set(master, "mode", 1); set(master, "vcaGroup", 5);
    set(p, "vcaGroup", 5); set(p, "followTolerance", 0); set(p, "tolerance", 200); set(p, "autoLevel", 1);
    set(reference, "tolerance", 0); p.prepareToPlay(48000, 512); reference.prepareToPlay(48000, 512);
    int sample = 0;
    for (int block = 0; block < 400; ++block)
    {
        for (int n = 0; n < 512; ++n, ++sample)
        {
            const float x = 0.1f * static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * 1000 * sample / 48000));
            for (int c = 0; c < 2; ++c) { a.setSample(c, n, x); b.setSample(c, n, x); }
        }
        run(p, a); run(reference, b);
    }
    check(std::abs(p.getOutputRmsDb() - reference.getOutputRmsDb()) < 0.03f, "level match normalises microtolerances without global gain");
}
void discreteStateRoundTrip()
{
    ConsoleLinkAudioProcessor p;
    for (const char* id : {"bypassAll", "lrLink", "phaseInvert", "delta", "hpf22", "slew", "crosstalk", "mono", "followTolerance", "channelLock", "toleranceBypass", "autoLevel"})
    {
        auto* parameter = p.apvts.getParameter(id); parameter->setValueNotifyingHost(0.714915f);
        const float before = parameter->getValue(); check(before == 1, "boolean quantised immediately");
        juce::MemoryBlock state; p.getStateInformation(state); parameter->setValueNotifyingHost(0.2f);
        p.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        check(parameter->getValue() == before, "boolean fractional host value round trip");
    }
    check(p.getProgramName(0).isNotEmpty(), "named default program");
}
void toleranceZeroClearsFilterMemory()
{
    ConsoleLinkAudioProcessor p; set(p, "tolerance", 200); p.prepareToPlay(48000, 512);
    juce::AudioBuffer<float> audio(2, 512); impulse(audio); run(p, audio);
    set(p, "tolerance", 0);
    for (int i = 0; i < 200; ++i) { audio.clear(); run(p, audio); }
    set(p, "tolerance", 200); audio.clear(); run(p, audio);
    check(audio.getMagnitude(0, 512) < 1e-8f, "no stale EQ tail when leaving zero tolerance");
}
void ratesAndThreads()
{
    ConsoleLinkAudioProcessor p;
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (int mode : { 0, 1 }) for (int amount : { 0, 100, 200 })
        {
            set(p, "mode", static_cast<float>(mode)); set(p, "tolerance", static_cast<float>(amount));
            for (int id = 1; id <= 64; ++id)
            {
                set(p, "channelId", static_cast<float>(id)); p.prepareToPlay(sr, 512);
                for (int size : { 0, 1, 64, 511 })
                {
                    juce::AudioBuffer<float> b(2, size); impulse(b); run(p, b);
                    for (int c = 0; c < 2; ++c) for (int n = 0; n < size; ++n) check(std::isfinite(b.getSample(c, n)), "finite variable-block DSP");
                }
            }
            juce::AudioBuffer<float> dc(2, 512);
            for (int block = 0; block < 1600; ++block)
            {
                for (int c = 0; c < 2; ++c) for (int n = 0; n < 512; ++n) dc.setSample(c, n, 0.01f);
                run(p, dc);
            }
            check(mode == 0 ? std::abs(dc.getSample(0, 511)) < 1e-6f : std::abs(dc.getSample(0, 511) - 0.01f) < 1e-6f, "Channel blocks DC; Buss preserves DC without HPF");
        }
    auto layout = p.getBusesLayout(); layout.inputBuses.set(0, juce::AudioChannelSet::mono()); layout.outputBuses.set(0, juce::AudioChannelSet::mono());
    check(p.setBusesLayout(layout), "mono supported"); p.prepareToPlay(48000, 64);
    juce::AudioBuffer<float> one(1, 64); impulse(one); run(p, one); check(std::isfinite(one.getSample(0, 0)) && p.getLatencySamples() == 0, "mono zero latency");
    juce::SharedResourcePointer<GlobalVcaState> global;
    ConsoleLinkAudioProcessor master, slave; set(master, "mode", 1); master.prepareToPlay(48000, 64); slave.prepareToPlay(48000, 64);
    std::thread a([&] { for (int i = 0; i < 3000; ++i) { set(master, "vcaGroup", static_cast<float>(i % 8 + 1)); set(master, "globalTolerance", static_cast<float>(i % 201)); } });
    std::thread b([&] { for (int i = 0; i < 3000; ++i) set(slave, "vcaGroup", static_cast<float>(i % 8 + 1)); });
    juce::AudioBuffer<float> audio(2, 64);
    for (int i = 0; i < 3000; ++i) { audio.clear(); run(master, audio); run(slave, audio); }
    a.join(); b.join(); set(master, "vcaGroup", 8); set(slave, "vcaGroup", 8); audio.clear(); run(master, audio); run(slave, audio);
    int count = 0; for (int i = 0; i < 8; ++i) { check(global->activeSlaves[i].load() >= 0, "no counter underflow under concurrency"); count += global->activeSlaves[i].load(); }
    check(count == 1 && master.getLinkedChannelCount() == 1, "concurrent registration reconciles");
}
void automaticUniqueIds()
{
    juce::SharedResourcePointer<GlobalVcaState> global;
    ConsoleLinkAudioProcessor source;
    set(source, "channelId", 1); set(source, "vcaGroup", 7);
    juce::MemoryBlock state; source.getStateInformation(state);
    std::vector<std::unique_ptr<ConsoleLinkAudioProcessor>> copies;
    for (int i = 0; i < 63; ++i)
    {
        auto p = std::make_unique<ConsoleLinkAudioProcessor>();
        p->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        check(p->apvts.getRawParameterValue("channelId")->load() == static_cast<float>(i + 2), "duplicate state selects next free ID");
        check(!p->hasDuplicateChannelId(), "clone has unique ID before first block");
        copies.push_back(std::move(p));
    }
    for (const auto& count : global->idUsers[6]) check(count.load() == 1, "64 distinct reservations");
    ConsoleLinkAudioProcessor overflow;
    overflow.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    check(overflow.apvts.getRawParameterValue("vcaGroup")->load() == 0 && !overflow.hasFreeChannelIds(), "65th instance stays local rather than duplicates");
    copies[4].reset();
    overflow.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    check(overflow.apvts.getRawParameterValue("channelId")->load() == 6 && overflow.hasFreeChannelIds(), "deleted instance frees its ID");
    set(overflow, "channelId", 1);
    check(!overflow.hasDuplicateChannelId(), "manual occupied choice resolves too");
    ConsoleLinkAudioProcessor other;
    set(other, "channelId", 1); set(other, "vcaGroup", 8);
    check(!other.hasDuplicateChannelId() && global->idUsers[7][0].load() == 1, "same ID allowed in different group");
    copies.clear(); set(overflow, "vcaGroup", 0);
    std::array<std::unique_ptr<ConsoleLinkAudioProcessor>, 16> concurrent;
    const auto duplicate = [&](int first) {
        for (int i = first; i < first + 8; ++i)
        {
            auto p = std::make_unique<ConsoleLinkAudioProcessor>();
            p->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
            concurrent[static_cast<size_t>(i)] = std::move(p);
        }
    };
    std::thread a([&] { duplicate(0); }), b([&] { duplicate(8); });
    a.join(); b.join();
    int total = 0;
    for (const auto& count : global->idUsers[6])
    { check(count.load() <= 1, "concurrent duplication cannot double-reserve"); total += count.load(); }
    check(total == 17, "all concurrent clones registered");
}
void fullGroupSetupUndo()
{
    juce::SharedResourcePointer<GlobalVcaState> global;
    ConsoleLinkAudioProcessor master; set(master, "mode", 1); set(master, "vcaGroup", 6);
    std::vector<std::unique_ptr<ConsoleLinkAudioProcessor>> channels;
    for (int id = 1; id <= 64; ++id)
    {
        auto p = std::make_unique<ConsoleLinkAudioProcessor>(); set(*p, "channelId", static_cast<float>(id)); set(*p, "vcaGroup", 6);
        channels.push_back(std::move(p));
    }
    for (int round = 0; round < 8; ++round)
    {
        check(master.prepareGroup(), "full group can redistribute atomically");
        for (const auto& count : global->idUsers[5]) check(count.load() == 1, "full group permutation keeps unique reservations");
        check(master.undoGroupSetup(), "full group undo succeeds");
        for (int i = 0; i < 64; ++i)
        {
            juce::MemoryBlock state; channels[static_cast<size_t>(i)]->getStateInformation(state);
            const auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
            const auto tree = juce::ValueTree::fromXml(*xml);
            check(static_cast<int>(tree.getChildWithProperty("id", "channelId").getProperty("value")) == i + 1, "undo restores actual effective ID, not only UI request");
        }
    }
}
void linkedNativeHeat()
{
    juce::SharedResourcePointer<GlobalVcaState> global;
    ConsoleLinkAudioProcessor master, channel, reference;
    set(master, "mode", 1); set(master, "vcaGroup", 4);
    set(master, "heatDrive", 6); set(master, "heatTone", 2);
    set(channel, "vcaGroup", 4); set(channel, "tolerance", 0); set(channel, "followTolerance", 0);
    set(reference, "tolerance", 0);
    check(global->groupHeatDrive[3].load() == 6 && global->groupHeatTone[3].load() == 2, "HEAT controls published before master audio");
    channel.prepareToPlay(48000, 256); reference.prepareToPlay(48000, 256);
    juce::AudioBuffer<float> a(2, 256), b(2, 256);
    double difference = 0;
    const auto render = [&](int block) {
        for (int c = 0; c < 2; ++c) for (int n = 0; n < 256; ++n)
        {
            const float x = 0.17803894f * std::sin(juce::MathConstants<float>::twoPi * 1000 * static_cast<float>(block * 256 + n) / 48000);
            a.setSample(c, n, x); b.setSample(c, n, x);
        }
        run(channel, a); run(reference, b);
        difference = 0;
        for (int n = 0; n < 256; ++n) difference += std::abs(a.getSample(0, n) - b.getSample(0, n));
    };
    for (int block = 0; block < 100; ++block) render(block);
    check(difference > 0.001 && channel.getHeatActivity() > 0 && master.getHeatActivity() > 0, "native HEAT adds density and reports group activity");
    check(channel.getLatencySamples() == 0 && master.getLatencySamples() == 0, "HEAT native remains zero latency");
    set(channel, "heatExclude", 1);
    for (int block = 100; block < 200; ++block) render(block);
    check(difference < 1e-5, "Channel HEAT bypass preserves console processing");
    check(std::abs(reference.getOutputPeakDb(0) + 15) < 0.15f, "sample peak meter calibrated independently of RMS");
    set(channel, "heatExclude", 0); set(master, "heatBypass", 1);
    for (int block = 200; block < 220; ++block) render(block);
    check(difference < 1e-5 && global->groupHeatBypass[3].load(), "Buss HEAT bypass reaches Channels");
    set(master, "heatBypass", 0);
    juce::MemoryBlock state; master.getStateInformation(state); set(master, "heatDrive", -4);
    master.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    check(global->groupHeatDrive[3].load() == 6, "restored HEAT publishes before master block");
    juce::MidiBuffer midi; master.processBlockBypassed(a, midi);
    check(global->groupHeatBypass[3].load(), "host master bypass neutralises HEAT");
    set(master, "vcaGroup", 0);
    check(global->groupHeatBypass[3].load() && global->groupHeatDrive[3].load() == 0, "master cleanup resets HEAT");
    for (const double sr : {44100.0, 48000.0, 96000.0, 192000.0})
        for (const float drive : {-10.0f, 10.0f})
        {
            flheat::NativeHeat stress;
            stress.prepare(sr); stress.beginBlock(drive, -10, false);
            for (int n = 0; n < 8000; ++n)
            { stress.beginSample(); check(std::isfinite(stress.tick(0, n % 2 == 0 ? 100.0f : -100.0f)), "HEAT LUT endpoints finite at four rates and both banks"); }
        }
}
}
int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    try
    {
        if (argc > 2 && juce::String(argv[1]) == "--golden") { writeAnalogOffReference(juce::String::fromUTF8(argv[2])); return 0; }
        if (argc > 1 && juce::String(argv[1]) == "--analog-bench") { analogBenchmark(); return 0; }
        runAnalogChecks();
        if (argc > 1 && juce::String(argv[1]) == "--scope-bench") { scopeAudioBenchmark(); return 0; }
        if (argc > 1 && juce::String(argv[1]) == "--scope-ui-bench") { scopeUiBenchmark(); return 0; }
        removedBussHpf(); registration(); stateAndFirstSample(); dspAndRamps(); frequencyAndMeter(); trimAndBypassRamps(); individualChannelBypass(); outputTrimPlacementAndMetering(); sleepingBypassAndWake(); stereoScopeCapture(); ratesAndThreads(); stereoMeterAndResampling(); groupToleranceSetup(); toleranceABAndLatencyGuard(); stereoWidthAndLevelMatch(); discreteStateRoundTrip(); toleranceZeroClearsFilterMemory(); automaticUniqueIds(); linkedNativeHeat(); fullGroupSetupUndo();
        std::cout << "PASS: registration/conflicts/cleanup/DAW bypass; restored sample zero; group ownership; 5 ms ramps; deterministic signatures/LR; Delta/Mono; HPF/crosstalk; RMS/CLIP; mono; 4 rates/64 IDs/3 tolerances/variable blocks; concurrent automation; RC shelves without all-pass; scope post-fader/closed capture/concurrent FIFO; sleeping bypass/wake/PDC; removed gain migration\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
}
