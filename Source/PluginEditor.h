#pragma once
#include "PluginProcessor.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include "FLDarkMetalLookAndFeel.h"

class ConsoleLinkAudioProcessorEditor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit ConsoleLinkAudioProcessorEditor(ConsoleLinkAudioProcessor&);
    ~ConsoleLinkAudioProcessorEditor() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void parentHierarchyChanged() override;
private:
    consoleSkin::Look look;
    juce::Component canvas;
    class OutputMeter final : public juce::Component
    {
    public:
        explicit OutputMeter(ConsoleLinkAudioProcessor& p) : processor(p)
        {
            setTooltipText(); displayRms = { p.getOutputRmsDb(0), p.getOutputRmsDb(1) };
        }
        void paint(juce::Graphics&) override;
        void tick();
    private:
        void setTooltipText() { setTitle("Output RMS and correlation"); setDescription("Post-fader RMS L/R, reference -18 dBFS, and stereo correlation."); }
        ConsoleLinkAudioProcessor& processor;
        std::array<float, 2> displayRms { -60, -60 };
        float correlation = 0;
        uint64_t lastSequence = 0;
        uint32_t lastActivity = juce::Time::getMillisecondCounter();
    } meter;
    class HeatDensityMeter final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        void paint(juce::Graphics&) override;
        float activity = 0;
    } heatMeter;
    class OutputLevelMeter final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        explicit OutputLevelMeter(ConsoleLinkAudioProcessor& p) : processor(p) {}
        void paint(juce::Graphics&) override;
        void tick();
    private:
        ConsoleLinkAudioProcessor& processor;
        std::array<float, 2> peaks { -60, -60 };
        uint64_t sequence = 0;
        uint32_t lastAudio = juce::Time::getMillisecondCounter();
    } outputMeter;
    class StereoScope final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        explicit StereoScope(ConsoleLinkAudioProcessor& p) : processor(p) { setOpaque(true); trace.preallocateSpace(128 * 6); }
        ~StereoScope() override { setCaptureActive(false); }
        void paint(juce::Graphics&) override;
        void resized() override;
        void setCaptureActive(bool active)
        {
            if (active == capturing) return;
            capturing = active;
            if (active) processor.addScopeViewer(); else processor.removeScopeViewer();
        }
    private:
        ConsoleLinkAudioProcessor& processor;
        ConsoleLinkAudioProcessor::ScopeFrame frame {};
        juce::Image grid;
        juce::Path trace;
        float envelope = 0.001f, opacity = 0;
        uint32_t lastFrame = 0;
        bool capturing = false;
    } stereoScope;
    void timerCallback() override;
    void updateMode();
    void showSetupMenu();
    void setParameter(const char*, float);
    void useSoftwareRenderer();
    ConsoleLinkAudioProcessor& processor;
    juce::ComboBox mode, channelId, group, quality;
    juce::Slider trim, tolerance, globalTolerance, heatDrive, heatTone, outputTrim;
    juce::ToggleButton analogButton { "ANALOG" };
    juce::ToggleButton heatBypass { "HEAT BYPASS" }, heatExclude { "HEAT BYPASS" };
    juce::ToggleButton bypassAll { "BYPASS ALL" }, lrLink { "L/R LINK" }, phase { juce::String::charToString(0x00d8) };
    juce::ToggleButton delta { juce::String::charToString(0x0394) };
    juce::ToggleButton follow { "FOLLOW" };
    juce::TextButton randomise { "RND" };
    juce::TooltipWindow tooltips { this, 700 };
    juce::Label modeLabel, idLabel, groupLabel, trimLabel, toleranceLabel, qualityLabel, globalToleranceLabel, effectiveLabel;
    juce::Label heatDriveLabel, heatToneLabel, outputTrimLabel, outputMeterLabel;
    using ComboAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
    std::unique_ptr<ComboAttachment> modeAttachment, idAttachment, groupAttachment, qualityAttachment;
    std::unique_ptr<SliderAttachment> trimAttachment, toleranceAttachment, globalToleranceAttachment;
    std::unique_ptr<SliderAttachment> heatDriveAttachment, heatToneAttachment, outputTrimAttachment;
    std::array<std::unique_ptr<ButtonAttachment>, 7> buttonAttachments;
    static constexpr int designWidth() noexcept { return 420; }
    static constexpr int designHeight() noexcept { return 744; }
    juce::String lastStatus;
    bool buss = false;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ConsoleLinkAudioProcessorEditor)
};
