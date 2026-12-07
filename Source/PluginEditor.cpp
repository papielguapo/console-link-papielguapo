#include "PluginEditor.h"
#include "PersonalSignature.h"
using namespace consoleSkin;
namespace {
void screw(juce::Graphics& g,float x,float y,float radius){g.setColour(juce::Colours::black.withAlpha(.65f));g.fillEllipse(x-radius,y-radius+1,radius*2,radius*2);g.setGradientFill(juce::ColourGradient(juce::Colour(0xff5d6062),x-radius,y-radius,juce::Colour(0xff121315),x+radius,y+radius,false));g.fillEllipse(x-radius,y-radius,radius*2,radius*2);g.setColour(juce::Colour(0xff08090a));g.drawLine(x-radius*.48f,y+radius*.48f,x+radius*.48f,y-radius*.48f,2);}
}

void ConsoleLinkAudioProcessorEditor::StereoScope::resized()
{
    if (getWidth() <= 0 || getHeight() <= 0) return;
    grid = juce::Image(juce::Image::ARGB,getWidth()*2,getHeight()*2,true,juce::SoftwareImageType());
    juce::Graphics g(grid); g.addTransform(juce::AffineTransform::scale(2.0f));
    const auto box=getLocalBounds().toFloat().reduced(0.5f);
    g.setColour(recess);g.fillRoundedRectangle(box,3);
    g.setColour(edge.withAlpha(.65f));g.drawRoundedRectangle(box,3,.8f);
    const float cx=getWidth()*.5f,cy=getHeight()*.5f+5;
    const float radius=juce::jmin(getWidth()-16.0f,getHeight()-26.0f)*.5f;
    juce::Path diamond;
    diamond.startNewSubPath(cx,cy-radius);diamond.lineTo(cx+radius,cy);
    diamond.lineTo(cx,cy+radius);diamond.lineTo(cx-radius,cy);diamond.closeSubPath();
    g.setColour(muted.withAlpha(.6f));g.strokePath(diamond,juce::PathStrokeType(.8f));
    g.setColour(muted.withAlpha(.22f));g.drawLine(cx-radius,cy,cx+radius,cy,.5f);
    g.setColour(orange.withAlpha(.3f));g.drawLine(cx,cy-radius,cx,cy+radius,.5f);
    g.setColour(muted.withAlpha(.25f));
    const float diagonal=radius*.5f;
    g.drawLine(cx-diagonal,cy-diagonal,cx+diagonal,cy+diagonal,.5f);
    g.drawLine(cx-diagonal,cy+diagonal,cx+diagonal,cy-diagonal,.5f);
    g.setFont(font(7,true));g.setColour(muted);
    g.drawText("STEREO",0,2,getWidth(),10,juce::Justification::centred);
    g.drawText("L",3,juce::roundToInt(cy)-4,8,8,juce::Justification::centred);
    g.drawText("R",getWidth()-11,juce::roundToInt(cy)-4,8,8,juce::Justification::centred);
}
void ConsoleLinkAudioProcessorEditor::StereoScope::paint(juce::Graphics& g)
{
    if(grid.isValid())g.drawImage(grid,getLocalBounds().toFloat());
    const int count=processor.readScopeFrame(frame);
    if(count>0)
    {
        lastFrame=juce::Time::getMillisecondCounter();
        float peak=0;
        for(int i=0;i<count;++i)
        {
            const auto& p=frame[static_cast<size_t>(i)];
            peak=juce::jmax(peak,juce::jmax(std::abs(p.left),std::abs(p.right)));
        }
        envelope=juce::jmax(.001f,juce::jmax(peak,envelope*.9f));
        const float cx=getWidth()*.5f,cy=getHeight()*.5f+5;
        const float radius=juce::jmin(getWidth()-16.0f,getHeight()-26.0f)*.5f;
        const float zoom=radius*.92f/envelope;
        trace.clear();
        const int displayStep=juce::jmax(1,(count+127)/128);
        for(int i=0;i<count;i+=displayStep)
        {
            const auto& p=frame[static_cast<size_t>(i)];
            const float m=.5f*p.left+.5f*p.right,s=.5f*p.right-.5f*p.left;
            const float x=cx+juce::jlimit(-radius,radius,s*zoom);
            const float y=cy-juce::jlimit(-radius,radius,m*zoom);
            trace.startNewSubPath(x-.1f,y);trace.lineTo(x+.1f,y);
        }
        opacity=juce::jlimit(0.0f,.8f,peak*8000);
    }
    else if(juce::Time::getMillisecondCounter()-lastFrame>processor.getMeterIdleThresholdMs())opacity*=.8f;
    if(opacity>.01f)
    {
        const auto colour=processor.getStereoCorrelation()<-.05f?juce::Colour(0xffe89065):orange;
        g.setColour(colour.withAlpha(opacity));
        g.strokePath(trace,juce::PathStrokeType(.75f,juce::PathStrokeType::curved,juce::PathStrokeType::rounded));
    }
}
void ConsoleLinkAudioProcessorEditor::OutputLevelMeter::tick()
{
    const auto now = juce::Time::getMillisecondCounter();
    const auto current = processor.getMeterSequence();
    if (current != sequence)
    {
        sequence = current; lastAudio = now;
        peaks = {processor.getOutputPeakDb(0), processor.getOutputPeakDb(1)};
    }
    else if (now - lastAudio > processor.getMeterIdleThresholdMs())
        for (auto& db : peaks) db = juce::jmax(-60.0f, db - 1.0f);
    repaint();
}
void ConsoleLinkAudioProcessorEditor::OutputLevelMeter::paint(juce::Graphics& g)
{
    const float top=16,bottom=static_cast<float>(getHeight()-42),height=bottom-top;
    const auto pos=[=](float db){return bottom-juce::jlimit(0.0f,1.0f,(db+60)/66)*height;};
    constexpr int steps=48;
    juce::ColourGradient thermal(juce::Colour(0xff3484df),0,0,juce::Colour(0xffe85b50),0,1,false);
    thermal.addColour(.35,juce::Colour(0xff4bbdd3));
    thermal.addColour(.65,juce::Colour(0xffedcf65));thermal.addColour(.85,orange);
    for(int c=0;c<2;++c)
    {
        const float x=1.0f+static_cast<float>(c)*12;
        g.setColour(recess);g.fillRoundedRectangle(x-1,top-2,9,height+4,2);
        const float normalized=juce::jlimit(0.0f,1.0f,(peaks[static_cast<size_t>(c)]+60)/66);
        for(int step=0;step<steps;++step)
        {
            const float level=static_cast<float>(step)/steps;
            g.setColour(level<normalized?thermal.getColourAtPosition(level):juce::Colour(0xff24292b));
            g.fillRect(x,bottom-(static_cast<float>(step)+1)*height/steps,7.0f,height/steps-1);
        }
        g.setFont(font(8,true));g.setColour(muted);
        g.drawText(c==0?"L":"R",juce::roundToInt(x)-2,0,11,12,juce::Justification::centred);
        const float peak=peaks[static_cast<size_t>(c)];
        g.setColour(peak>0?juce::Colour(0xffff635b):muted);g.setFont(font(7,true));
        g.drawText(juce::String(c==0?"L ":"R ")+(peak<=-60?juce::String("-inf"):juce::String(peak,1)),
                   0,getHeight()-34+c*11,getWidth(),11,juce::Justification::centredLeft);
    }
    for(int db:{-60,-48,-36,-24,-12,-6,0,6})
    {
        g.setColour(db==0?orange:muted);g.setFont(font(7));
        g.drawText((db>0?"+":"")+juce::String(db),23,juce::roundToInt(pos(static_cast<float>(db)))-5,21,10,juce::Justification::centredLeft);
    }
    g.setColour(orange);g.drawHorizontalLine(juce::roundToInt(pos(0)),0,20);
    g.setColour(muted);g.setFont(font(7,true));g.drawText("dBFS",0,getHeight()-10,getWidth(),8,juce::Justification::centred);
}
void ConsoleLinkAudioProcessorEditor::OutputMeter::paint(juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    g.setColour(recess); g.fillRoundedRectangle(r, 4);
    g.setColour(edge.withAlpha(0.65f)); g.drawRoundedRectangle(r.reduced(0.5f), 4, 1);
    const float x = 26, width = r.getWidth() - 91;
    const auto pos = [=](float db) { return x + juce::jlimit(0.0f, 1.0f, (db + 60) / 66) * width; };
    g.setColour(muted); g.setFont(font(8, true));
    g.drawText("RMS / REF -18 dBFS", 5, 2, 170, 11, juce::Justification::centredLeft);
    for (int c = 0; c < 2; ++c)
    {
        const float y = static_cast<float>(20 + c * 16);
        const float db = displayRms[static_cast<size_t>(c)];
        g.setColour(text); g.setFont(font(10, true));
        g.drawText(c == 0 ? "L" : "R", 5, static_cast<int>(y) - 4, 14, 12, juce::Justification::centred);
        g.setColour(juce::Colour(0xff050607)); g.fillRect(x - 1, y - 1, width + 2, 7.0f);
        const float stops[] {-60, -18, -6, 6};
        const juce::Colour colours[] {juce::Colour(0xff3484df), orange, juce::Colour(0xffe85b50)};
        for (int i = 0; i < 3; ++i)
        {
            const float left = pos(stops[i]), right = juce::jmin(pos(db), pos(stops[i + 1]));
            if (right > left) { g.setColour(colours[i]); g.fillRect(left, y, right - left, 5.0f); }
        }
        g.setColour(text.withAlpha(0.5f)); g.fillRect(pos(-18), y - 1, 1.0f, 7.0f);
        g.setColour(text); g.drawText(db <= -60 ? "-inf" : juce::String(db, 1), getWidth() - 61, static_cast<int>(y) - 4, 55, 13, juce::Justification::centredRight);
    }
    g.setFont(font(8, true)); g.setColour(muted);
    for (int tick : {-48, -18, -6, 0})
        g.drawText(juce::String(tick), juce::roundToInt(pos(static_cast<float>(tick))) - 9, 47, 18, 10, juce::Justification::centred);
    const float cx = 45, cw = r.getWidth() - 91, cy = 68;
    const float centre = cx + cw * 0.5f, marker = centre + correlation * cw * 0.5f;
    g.drawText("CORR", 5, 62, 32, 13, juce::Justification::centredLeft);
    g.setColour(juce::Colour(0xff050607)); g.fillRoundedRectangle(cx, cy - 3, cw, 6, 2);
    g.setColour(correlation < 0 ? juce::Colour(0xffdf6c62) : juce::Colour(0xff79be81));
    g.fillRect(juce::jmin(centre, marker), cy - 2, juce::jmax(1.0f, std::abs(marker - centre)), 4.0f);
    g.setColour(text); g.fillRect(marker - 1, cy - 4, 2.0f, 8.0f);
    g.setColour(muted); g.fillRect(centre, cy - 4, 1.0f, 8.0f);
    g.drawText("-1", static_cast<int>(cx) - 5, 75, 15, 8, juce::Justification::centred);
    g.drawText("0", static_cast<int>(centre) - 7, 75, 15, 8, juce::Justification::centred);
    g.drawText("+1", static_cast<int>(cx + cw) - 10, 75, 18, 8, juce::Justification::centred);
    g.setFont(font(9, true)); g.drawText(juce::String(correlation, 2), getWidth() - 42, 61, 38, 15, juce::Justification::centredRight);
}
void ConsoleLinkAudioProcessorEditor::HeatDensityMeter::paint(juce::Graphics& g)
{
    const auto frame = getLocalBounds().toFloat().reduced(0.5f);
    g.setColour(juce::Colour(0xff08090a)); g.fillRoundedRectangle(frame, 3);
    g.setColour(edge.withAlpha(0.75f)); g.drawRoundedRectangle(frame, 3, 1);
    const auto bar = frame.reduced(4, 3);
    const float centre = bar.getCentreX();
    const float extent = (bar.getWidth() - 2) * 0.5f;
    constexpr int segments = 16;
    const float step = extent / segments;
    const float amount = juce::jlimit(0.0f, 1.0f, activity);
    for (int i = 0; i < segments; ++i)
    {
        const float illumination = juce::jlimit(0.0f, 1.0f, amount * segments - static_cast<float>(i));
        const auto lit = juce::Colour(0xffffd18a).interpolatedWith(orange, static_cast<float>(i) / segments);
        g.setColour(juce::Colour(0xff27241e).interpolatedWith(lit, illumination));
        const float distance = 1 + static_cast<float>(i) * step;
        const float width = juce::jmax(0.5f, step - 0.8f);
        g.fillRect(centre + distance, bar.getY(), width, bar.getHeight());
        g.fillRect(centre - distance - width, bar.getY(), width, bar.getHeight());
    }
    g.setColour(amount > 0 ? juce::Colour(0xffffdfaa) : muted.withAlpha(0.35f));
    g.fillRect(centre - 0.5f, bar.getY(), 1.0f, bar.getHeight());
}
void ConsoleLinkAudioProcessorEditor::OutputMeter::tick()
{
    const auto sequence = processor.getMeterSequence();
    const auto now = juce::Time::getMillisecondCounter();
    if (sequence != lastSequence)
    {
        lastSequence = sequence; lastActivity = now;
        displayRms = {processor.getOutputRmsDb(0), processor.getOutputRmsDb(1)};
        correlation = processor.getOutputRmsDb() > -60 ? processor.getStereoCorrelation() : 0;
    }
    else if (now - lastActivity > processor.getMeterIdleThresholdMs())
    {
        for (auto& db : displayRms) db = juce::jmax(-60.0f, db - 1.0f);
        correlation *= 0.9f;
    }
    repaint();
}
ConsoleLinkAudioProcessorEditor::ConsoleLinkAudioProcessorEditor(ConsoleLinkAudioProcessor& p)
    : AudioProcessorEditor(&p), meter(p), outputMeter(p), stereoScope(p), processor(p)
{
    const int savedWidth = processor.getEditorWidth();
    setLookAndFeel(&look);
    canvas.setInterceptsMouseClicks(false, true); addAndMakeVisible(canvas);
    mode.addItemList({ "Channel", "VCA" }, 1);
    channelId.setComponentID("channelId");
    for (int i = 1; i <= 64; ++i) channelId.addItem(juce::String(i).paddedLeft('0', 2), i);
    group.addItem("Off", 1);
    for (int i = 1; i <= 8; ++i) group.addItem(juce::String(i), i + 1);
    quality.addItemList({ "Off / Native", "2-point linear", "6-point Hermite", "16-point sinc", "24-point sinc", "32-point sinc", "64-point sinc", "128-point sinc", "256-point sinc", "512-point sinc" }, 1);
    for (auto* combo : { &mode, &channelId, &group, &quality })
    {
        combo->setScrollWheelEnabled(true);
        combo->setJustificationType(juce::Justification::centred); canvas.addAndMakeVisible(combo);
    }
    for (auto* knob : { &trim, &tolerance, &heatDrive, &heatTone })
    {
        knob->setLookAndFeel(&look);
        knob->setColour(juce::Slider::textBoxBackgroundColourId, recess);
        knob->setColour(juce::Slider::textBoxOutlineColourId, recess);
        knob->setColour(juce::Slider::textBoxTextColourId, orange);
        knob->setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        knob->setTextBoxStyle(juce::Slider::TextBoxBelow, false, 88, 20);
        knob->setTextValueSuffix(knob == &tolerance ? " %" : (knob == &heatDrive || knob == &heatTone ? "" : " dB"));
        knob->setDoubleClickReturnValue(true, knob == &tolerance ? 100.0 : 0.0);
        knob->setNumDecimalPlacesToDisplay(1);
        knob->setVelocityModeParameters(0.35, 1, 0, true,
            static_cast<juce::ModifierKeys::Flags>(juce::ModifierKeys::shiftModifier | juce::ModifierKeys::ctrlModifier));
        knob->setRotaryParameters(juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
        canvas.addAndMakeVisible(knob);
    }
    const auto label = [this](juce::Label& l, const char* v) {
        l.setText(v, juce::dontSendNotification); l.setFont(font(12, true));
        l.setColour(juce::Label::textColourId, muted); l.setJustificationType(juce::Justification::centred); canvas.addAndMakeVisible(l);
    };
    label(modeLabel, "MODE"); label(idLabel, "CHANNEL ID"); label(groupLabel, "VCA GROUP");
    label(heatDriveLabel, "DRIVE"); label(heatToneLabel, "TONE");
    label(trimLabel, "PREAMP");
    label(toleranceLabel, "TOLERANCE"); label(qualityLabel, "RESAMPLING");
    const std::array<juce::ToggleButton*, 7> buttons { &bypassAll, &lrLink, &phase, &delta, &heatBypass, &heatExclude, &follow };
    constexpr std::array<const char*, 7> keys { "bypassAll", "lrLink", "phaseInvert", "delta", "heatBypass", "heatExclude", "followTolerance" };
    for (size_t i = 0; i < buttons.size(); ++i)
    {
        canvas.addAndMakeVisible(buttons[i]); buttonAttachments[i] = std::make_unique<ButtonAttachment>(processor.apvts, keys[i], *buttons[i]);
    }
    randomise.setColour(juce::TextButton::buttonColourId, panel);
    randomise.setColour(juce::TextButton::textColourOffId, muted);
    randomise.onClick = [this] { processor.randomiseChannelId(); };
    canvas.addAndMakeVisible(randomise); canvas.addAndMakeVisible(meter);
    canvas.addAndMakeVisible(globalTolerance); canvas.addAndMakeVisible(effectiveLabel);
    label(globalToleranceLabel, "TOLERANCE LINKED");
    globalTolerance.setLookAndFeel(&look); globalTolerance.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    globalTolerance.setRotaryParameters(juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    globalTolerance.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 88, 20);
    globalTolerance.setTextValueSuffix(" %"); globalTolerance.setNumDecimalPlacesToDisplay(1);
    globalTolerance.setDoubleClickReturnValue(true, 100);
    globalTolerance.setColour(juce::Slider::trackColourId, orange);
    globalTolerance.setColour(juce::Slider::thumbColourId, text);
    globalTolerance.setVelocityModeParameters(0.35, 1, 0, true, static_cast<juce::ModifierKeys::Flags>(juce::ModifierKeys::shiftModifier | juce::ModifierKeys::ctrlModifier));
    effectiveLabel.setFont(font(14, true)); effectiveLabel.setJustificationType(juce::Justification::centred);
    effectiveLabel.setColour(juce::Label::backgroundColourId, recess); effectiveLabel.setColour(juce::Label::textColourId, orange);
    effectiveLabel.setInterceptsMouseClicks(false, false);
    canvas.addAndMakeVisible(heatMeter);
    bypassAll.setComponentID("consoleBypass");
    analogButton.setComponentID("analogSwitch");canvas.addAndMakeVisible(analogButton);
    analogButton.onClick = [this] { processor.toggleAnalogFromUi();analogButton.setToggleState(processor.getAnalogActive(),juce::dontSendNotification); };
    analogButton.setTooltip("ANALOG: microvariaciones independientes L/R de respuesta y fase, con deriva suave y sin ruido anadido. Diferencia L/R regula su separacion (0% = iguales). L/R LINK solo enlaza la firma fija de Tolerance. VCA controla el grupo; Channel permite excluir su pista. Sin VCA es local.");
    heatBypass.setComponentID("heatSwitch"); heatExclude.setComponentID("heatSwitch");
    heatBypass.setButtonText("HEAT"); heatExclude.setButtonText("HEAT");
    label(outputTrimLabel, "TRIM"); label(outputMeterLabel, "OUT");
    outputTrimLabel.setFont(font(11, true)); outputMeterLabel.setFont(font(9, true));
    outputTrim.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    outputTrim.setRotaryParameters(juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    outputTrim.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 88, 20);
    outputTrim.setColour(juce::Slider::textBoxBackgroundColourId, recess);
    outputTrim.setColour(juce::Slider::textBoxOutlineColourId, recess);
    outputTrim.setColour(juce::Slider::textBoxTextColourId, orange);
    outputTrim.setTextValueSuffix(" dB"); outputTrim.setNumDecimalPlacesToDisplay(1);
    outputTrim.setDoubleClickReturnValue(true, 0.0);
    outputTrim.setVelocityModeParameters(0.35, 1, 0, true, static_cast<juce::ModifierKeys::Flags>(juce::ModifierKeys::shiftModifier | juce::ModifierKeys::ctrlModifier));
    outputTrim.setTooltip("Ganancia de salida despues del procesamiento, +/-48 dB. No cambia el empuje hacia HEAT. Doble clic: 0 dB; Shift/Ctrl: ajuste fino.");
    canvas.addAndMakeVisible(outputTrim); canvas.addAndMakeVisible(outputMeter);
    canvas.addAndMakeVisible(stereoScope); stereoScope.setComponentID("stereoScope");
    stereoScope.setTooltip("Estereoscopio post-fader en diamante: vertical = mono, horizontal/tono rojizo = contrafase. Zoom visual automatico, no nivel absoluto. Correlacion numerica a frecuencia completa.");
    outputMeter.setTooltip("Picos de muestra L/R de salida despues de TRIM. Escala termica azul-rojo y marca de 0 dBFS.");
    heatMeter.setTooltip("Actividad HEAT: residual sin ganancia limpia ni DC, escala logaritmica. Tono/fase tambien pueden contribuir. No es THD.");
    heatExclude.setTooltip("Excluye solo HEAT de esta pista; mantiene VCA, Tolerance y utilidades.");
    heatBypass.setTooltip("Bypass HEAT en todos los Channel del grupo. HEAT es 1x / cero latencia.");
    auto& state = processor.apvts;
    heatDriveAttachment = std::make_unique<SliderAttachment>(state, "heatDrive", heatDrive);
    heatToneAttachment = std::make_unique<SliderAttachment>(state, "heatTone", heatTone);
    modeAttachment = std::make_unique<ComboAttachment>(state, "mode", mode);
    idAttachment = std::make_unique<ComboAttachment>(state, "channelId", channelId);
    groupAttachment = std::make_unique<ComboAttachment>(state, "vcaGroup", group);
    qualityAttachment = std::make_unique<ComboAttachment>(state, "resamplingQuality", quality);
    trimAttachment = std::make_unique<SliderAttachment>(state, "localTrim", trim);
    outputTrimAttachment = std::make_unique<SliderAttachment>(state, "postTrim", outputTrim);
    globalToleranceAttachment = std::make_unique<SliderAttachment>(state, "globalTolerance", globalTolerance);
    toleranceAttachment = std::make_unique<SliderAttachment>(state, "tolerance", tolerance);
    mode.onChange = [this] { updateMode(); }; group.onChange = [this] { repaint(); };
    mode.setTooltip("Channel antes del saturador de pista; Buss al principio del Master.");
    group.setTooltip("Mismo grupo en las pistas y un solo Buss controlador.");
    trim.setTooltip("PREAMP: ganancia limpia antes de HEAT; aumenta o reduce su empuje. Doble clic: 0 dB; Shift/Ctrl: ajuste fino.");
    tolerance.setTooltip("0-200%: microganancia y dos etapas RC de fase minima, sin all-pass decorrelador. Doble clic: 100%.");
    lrLink.setTooltip("Enlaza la firma fija de Tolerance: ON = igual L/R; OFF = variacion R independiente. ANALOG conserva sus propias microvariaciones L/R, reguladas por Diferencia L/R en el menu.");
    phase.setTooltip("Invierte la polaridad con rampa de 5 ms.");
    delta.setTooltip("Escucha wet - dry. El dry es la entrada original de esta instancia.");
    randomise.setTooltip("Asigna un ID libre en el grupo.");
    follow.setTooltip("Sigue Tolerance del Buss. Sin Buss usa el ajuste local. Al apagarlo recupera el porcentaje local guardado.");
    globalTolerance.setTooltip("Tolerance global 0-200%. Solo modifica los Channel en FOLLOW no bloqueados. Doble clic: 100%.");
    randomise.setTooltip("Busca un ID diferente y libre dentro del grupo. No cambia si todos estan ocupados.");
    setResizable(true, true); setResizeLimits(164, 291, 672, 1190);
    getConstrainer()->setFixedAspectRatio(static_cast<double>(designWidth()) / designHeight());
    const int width = savedWidth;
    setSize(width, juce::roundToInt(static_cast<double>(width) * static_cast<double>(designHeight()) / designWidth()));
    quality.setTooltip("Tu FL Resampling Quality: Off = 0 muestras; activo = 553 muestras. Cambia Off/On con el transporte parado.");
    updateMode(); timerCallback(); startTimerHz(30);
}
ConsoleLinkAudioProcessorEditor::~ConsoleLinkAudioProcessorEditor()
{
    stopTimer(); setLookAndFeel(nullptr);
}

void ConsoleLinkAudioProcessorEditor::updateMode()
{
    buss = processor.apvts.getRawParameterValue("mode")->load() > 0.5f;
    const auto visible = [](bool show, std::initializer_list<juce::Component*> components) {
        for (auto* component : components) component->setVisible(show);
    };
    visible(!buss, { &channelId, &idLabel, &randomise, &lrLink, &follow, &tolerance, &toleranceLabel, &phase, &delta, &heatExclude });
    visible(buss, { &quality, &qualityLabel, &globalTolerance, &globalToleranceLabel, &heatDrive, &heatTone, &heatDriveLabel, &heatToneLabel, &heatBypass });
    bypassAll.setVisible(true);
    bypassAll.setButtonText("IN");
    bypassAll.setTooltip(buss ? "A/B de todas las instancias CONSOLE LINK del grupo. No controla otros plugins."
        : "Bypass de esta instancia Channel completa: Tolerance, Trim, HEAT y utilidades. Rampa de 5 ms; no afecta a otras pistas.");
    idLabel.setColour(juce::Label::textColourId, orange);
    const bool conflict = buss && processor.hasMasterConflict();
    bypassAll.setEnabled(!conflict);
    trim.setVisible(!buss); trimLabel.setVisible(!buss);
    getConstrainer()->setFixedAspectRatio(static_cast<double>(designWidth()) / designHeight());
    setSize(getWidth(), juce::roundToInt(getWidth() * static_cast<double>(designHeight()) / designWidth()));
    resized(); repaint();
}
void ConsoleLinkAudioProcessorEditor::timerCallback()
{
    useSoftwareRenderer();
    analogButton.setToggleState(processor.getAnalogActive(),juce::dontSendNotification);
    analogButton.setEnabled(!buss || !processor.hasMasterConflict());
    stereoScope.setCaptureActive(isShowing()); stereoScope.repaint();
    if (buss != (processor.apvts.getRawParameterValue("mode")->load() > 0.5f)) updateMode();
    const bool conflict = buss && processor.hasMasterConflict();
    bypassAll.setEnabled(!conflict);
    const bool frozen = processor.apvts.getRawParameterValue("channelLock")->load() > 0.5f;
    const bool remote = processor.isFollowingTolerance();
    tolerance.setEnabled(!frozen && !remote);
    randomise.setEnabled(!frozen); channelId.setEnabled(!frozen); lrLink.setEnabled(!frozen);
    follow.setEnabled(!frozen);
    tolerance.getProperties().set("effectiveValue", processor.getEffectiveTolerance());
    tolerance.getProperties().set("remote", remote || frozen);
    tolerance.repaint(); // Follow the effective Buss value even while locally disabled.
    effectiveLabel.setVisible(!buss && (remote || frozen));
    effectiveLabel.setText(juce::String(processor.getEffectiveTolerance(), 1) + " %", juce::dontSendNotification);
    qualityLabel.setText("QUALITY", juce::dontSendNotification);
    globalTolerance.setEnabled(!conflict && group.getSelectedId() > 1);
    heatDrive.setEnabled(!conflict && group.getSelectedId() > 1); heatTone.setEnabled(!conflict && group.getSelectedId() > 1);
    heatBypass.setEnabled(!conflict && group.getSelectedId() > 1);
    heatMeter.activity = processor.getHeatActivity();
    if (!buss && processor.getOutputRmsDb() <= -60) heatMeter.activity = 0;
    heatMeter.repaint();
    meter.tick(); outputMeter.tick();
    const auto status = processor.getLinkStatus();
    if (status != lastStatus) { lastStatus = status; repaint(); }
}
void ConsoleLinkAudioProcessorEditor::useSoftwareRenderer()
{
   #if JUCE_WINDOWS
    if (auto* peer = getPeer())
        if (peer->getCurrentRenderingEngine() != 0) peer->setCurrentRenderingEngine(0);
   #endif
}
void ConsoleLinkAudioProcessorEditor::parentHierarchyChanged()
{
    useSoftwareRenderer();
}
void ConsoleLinkAudioProcessorEditor::mouseDown(const juce::MouseEvent& event)
{
    if (event.mods.isPopupMenu()) showSetupMenu();
}
void ConsoleLinkAudioProcessorEditor::setParameter(const char* id, float value)
{
    auto* p = processor.apvts.getParameter(id); p->beginChangeGesture(); p->setValueNotifyingHost(p->convertTo0to1(value)); p->endChangeGesture();
}
void ConsoleLinkAudioProcessorEditor::showSetupMenu()
{
    juce::PopupMenu menu;
    const bool locked = processor.apvts.getRawParameterValue("channelLock")->load() > 0.5f;
    if (buss)
    {
        menu.addSectionHeader("GROUP SETUP");
        menu.addItem(1, "Preparar grupo: IDs libres + FOLLOW", !processor.hasMasterConflict() && group.getSelectedId() > 1);
        menu.addItem(2, "Redistribuir IDs (respetar bloqueados)", !processor.hasMasterConflict() && group.getSelectedId() > 1);
        menu.addItem(3, "Deshacer ultimo ajuste de grupo", processor.canUndoGroupSetup());
        const float legacyTrim = processor.apvts.getRawParameterValue("localTrim")->load();
        if (std::abs(legacyTrim) > 0.01f) menu.addItem(30, "Restablecer Preamp heredado (" + juce::String(legacyTrim, 1) + " dB) a 0 dB");
    }
    menu.addSectionHeader(buss ? "GLOBAL TOLERANCE" : "LOCAL TOLERANCE");
    menu.addItem(10, "0%: sin microtolerancias", buss || !locked);
    menu.addItem(11, "50%", buss || !locked); menu.addItem(12, "100%", buss || !locked);
    menu.addItem(13, "A/B solo Tolerance (bypass)", true, processor.apvts.getRawParameterValue("toleranceBypass")->load() > 0.5f);
    menu.addItem(14, "Compensar nivel de comparacion (+/-3 dB)", true, processor.apvts.getRawParameterValue("autoLevel")->load() > 0.5f);
    if (!buss)
    {
        menu.addItem(15, "Bloquear pista / congelar Tolerance", true, locked);
        menu.addItem(16, "Seguir Tolerance del Buss", !locked, processor.apvts.getRawParameterValue("followTolerance")->load() > 0.5f);
        menu.addSectionHeader("DIFERENCIA L/R");
        for (int i = 0; i < 4; ++i)
        {
            constexpr int amounts[] {0, 25, 50, 100};
            menu.addItem(20 + i, juce::String(amounts[i]) + "%", !locked, static_cast<int>(processor.apvts.getRawParameterValue("stereoDifference")->load()) == amounts[i]);
        }
    }
    else menu.addSectionHeader("CORRELACION L/R: " + juce::String(processor.getStereoCorrelation(), 2));
    juce::PopupMenu zoom;
    constexpr int widths[] {180, 232, 300, 480, 672};
    for (int i = 0; i < 5; ++i)
        zoom.addItem(100 + i, juce::String(widths[i]) + " x " + juce::String(juce::roundToInt(widths[i] * static_cast<double>(designHeight()) / designWidth())), true, std::abs(getWidth() - widths[i]) < 3);
    menu.addSeparator(); menu.addSubMenu("Tamano / Zoom", zoom);
    juce::Component::SafePointer<ConsoleLinkAudioProcessorEditor> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(), [safe](int action) {
        if (safe == nullptr || action == 0) return;
        if (action >= 100 && action <= 104)
        {
            constexpr int sizes[] {180, 232, 300, 480, 672};
            safe->setSize(sizes[action - 100], juce::roundToInt(sizes[action - 100] * static_cast<double>(safe->designHeight()) / safe->designWidth()));
            return;
        }
        if (action == 1 || action == 2) safe->processor.prepareGroup(action == 1);
        if (action == 3) safe->processor.undoGroupSetup();
        if (action == 30) safe->setParameter("localTrim", 0);
        if (action >= 10 && action <= 12)
        {
            constexpr float amounts[] {0, 50, 100};
            if (!safe->buss) safe->setParameter("followTolerance", 0);
            safe->setParameter(safe->buss ? "globalTolerance" : "tolerance", amounts[action - 10]);
        }
        if (action == 13) safe->setParameter("toleranceBypass", safe->processor.apvts.getRawParameterValue("toleranceBypass")->load() > 0.5f ? 0.0f : 1.0f);
        if (action == 15) safe->setParameter("channelLock", safe->processor.apvts.getRawParameterValue("channelLock")->load() > 0.5f ? 0.0f : 1.0f);
        if (action == 16) safe->setParameter("followTolerance", safe->processor.apvts.getRawParameterValue("followTolerance")->load() > 0.5f ? 0.0f : 1.0f);
        if (action == 14) safe->setParameter("autoLevel", safe->processor.apvts.getRawParameterValue("autoLevel")->load() > 0.5f ? 0.0f : 1.0f);
        if (action >= 20 && action <= 23) { constexpr float amounts[] {0, 25, 50, 100}; safe->setParameter("stereoDifference", amounts[action - 20]); }
        safe->timerCallback();
    });
}
void ConsoleLinkAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.addTransform(juce::AffineTransform::scale(getWidth()/420.0f));
    g.fillAll(background); metalPanel(g,{0,0,420,744});
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xff727579),0,0,juce::Colour(0xff202225),420,744,false));
    g.drawRect(1,1,418,742,2);
    screw(g,105,22,8); screw(g,315,22,8); screw(g,105,721,8); screw(g,315,721,8);
    g.setColour(text); g.setFont(font(18,true));
    g.drawText("CONSOLE LINK",116,9,188,20,juce::Justification::centred);
    g.setColour(orange); g.setFont(font(7,true));
    g.drawText("STEREO / 500",131,29,158,11,juce::Justification::centred);
    g.setColour(text.withAlpha(.65f)); g.drawRoundedRectangle(20,45,380,655,13,1.1f);
    g.setColour(groupColour(group.getSelectedId()-1)); g.fillRoundedRectangle(193,65,3,16,1);
    g.setColour(muted); g.setFont(font(11,true)); g.drawText("VCA",162,65,29,17,juce::Justification::centred);
    g.setColour(processor.hasMasterConflict()||processor.hasDuplicateChannelId()?orange:muted);
    g.setFont(font(10,true)); g.drawText(processor.getLinkStatus(),44,89,268,16,juce::Justification::centred);
    g.setColour(edge.withAlpha(.45f)); g.drawVerticalLine(318,112,486);
    g.setColour(orange); g.setFont(font(12,true));
    g.drawText(buss ? "HEAT" : "CHANNEL",56,110,240,20,juce::Justification::centred);
    g.setColour(orange.withAlpha(.45f)); g.drawHorizontalLine(120,56,131); g.drawHorizontalLine(120,221,296);
    if (!buss)
    {
        g.setColour(muted); g.setFont(font(10,true));
        g.drawText("1X NATIVE / 0 LATENCY",44,670,332,18,juce::Justification::centred);
        g.setColour(orange); g.setFont(font(10,true)); g.drawText("HEAT",184,278,112,14,juce::Justification::centred);
    }
    sv::drawPersonalSignature(g,{158,710,104,23},text);
}
void ConsoleLinkAudioProcessorEditor::resized()
{
    const float factor = static_cast<float>(getWidth()) / designWidth();
    canvas.setBounds(0,0,designWidth(),designHeight()); canvas.setTransform(juce::AffineTransform::scale(factor));
    processor.setEditorWidth(getWidth());
    modeLabel.setVisible(false); groupLabel.setVisible(false);
    mode.setBounds(46,62,111,23); group.setBounds(203,62,109,23);
    // Every rotary control uses the same dimensions, including its value display.
    constexpr int knobWidth = 104, knobHeight = 114;
    const auto knob = [=](juce::Slider& slider,int x,int y){slider.setBounds(x,y,knobWidth,knobHeight);};
    outputTrimLabel.setBounds(184,338,112,20);knob(outputTrim,188,360);
    outputMeterLabel.setBounds(328,114,44,20);outputMeter.setBounds(328,140,44,346);
    toleranceLabel.setBounds(56,338,112,20);knob(tolerance,60,360);
    globalToleranceLabel.setText("TOLERANCE",juce::dontSendNotification);
    globalToleranceLabel.setBounds(56,338,112,20);globalToleranceLabel.setFont(font(12,true));
    knob(globalTolerance,60,360);effectiveLabel.setBounds(68,454,88,20);
    heatDriveLabel.setBounds(56,138,112,20);heatToneLabel.setBounds(184,138,112,20);
    knob(heatDrive,60,160);knob(heatTone,188,160);
    trimLabel.setBounds(56,138,112,20);knob(trim,60,160);
    idLabel.setBounds(184,138,112,18);channelId.setBounds(188,160,104,32);
    randomise.setBounds(188,200,104,22);lrLink.setBounds(188,225,104,22);follow.setBounds(188,250,104,22);
    phase.setBounds(60,278,44,22);delta.setBounds(112,278,44,22);
    heatMeter.setBounds(56,buss ? 284 : 304,240,14);
    meter.setBounds(44,484,232,90);stereoScope.setBounds(284,484,92,92);
    heatBypass.setBounds(82,585,76,76);heatExclude.setBounds(82,585,76,76);
    analogButton.setBounds(172,585,76,76);
    bypassAll.setBounds(262,585,76,76);
    qualityLabel.setBounds(44,671,76,18);quality.setBounds(122,668,174,24);
}
