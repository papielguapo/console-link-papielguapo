#include "PluginProcessor.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace
{
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
void set(ConsoleLinkAudioProcessor& p,const char* key,float value)
{
    auto* parameter=p.apvts.getParameter(key);require(parameter!=nullptr,"ANALOG parameter exists");
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}
std::vector<float> render(int id,bool analog,bool linked,int blockSize,double rate=48000,float spread=100)
{
    ConsoleLinkAudioProcessor p;set(p,"channelId",static_cast<float>(id));
    set(p,"tolerance",0);set(p,"lrLink",linked?1.0f:0.0f);set(p,"analog",analog?1.0f:0.0f);
    set(p,"stereoDifference",spread);
    p.prepareToPlay(rate,512);
    const int count=static_cast<int>(rate*3);std::vector<float> result(static_cast<size_t>(count)*2);
    juce::MidiBuffer midi;
    for(int position=0;position<count;)
    {
        const int length=std::min(blockSize,count-position);juce::AudioBuffer<float> audio(2,length);
        for(int i=0;i<length;++i)
        {
            const double t=(position+i)/rate;
            const float x=static_cast<float>(.2*std::sin(t*997*juce::MathConstants<double>::twoPi)+.1*std::sin(t*8039*juce::MathConstants<double>::twoPi));
            audio.setSample(0,i,x);audio.setSample(1,i,x);
        }
        p.processBlock(audio,midi);
        for(int c=0;c<2;++c)for(int i=0;i<length;++i)
        {const float y=audio.getSample(c,i);require(std::isfinite(y),"ANALOG output finite");result[static_cast<size_t>(c*count+position+i)]=y;}
        position+=length;
    }
    require(p.getLatencySamples()==0,"ANALOG zero latency");return result;
}
}

void runAnalogChecks()
{
    {
        bool independentDirections=false;
        for(int id=1;id<=12;++id)
        {
            consoleAnalog::Drift drift;drift.reset(1000,id,1);
            consoleAnalog::Drift::Frame previous {};
            for(int n=0;n<60000;++n)
            {
                const auto& frame=drift.advance();
                for(size_t side=0;side<2;++side)
                {
                    require(std::isfinite(frame[side][0])&&std::abs(frame[side][0])<0.00058f,"broad gain drift kept below about 0.005 dB");
                    require(std::isfinite(frame[side][1])&&std::abs(frame[side][1])<0.00465f,"low-band drift bounded and subtle");
                    require(std::isfinite(frame[side][2])&&std::abs(frame[side][2])<0.00465f,"high-band drift bounded and subtle");
                    const float lowChange=frame[side][1]-previous[side][1],highChange=frame[side][2]-previous[side][2];
                    independentDirections=independentDirections||(lowChange*highChange<0);
                }
                previous=frame;
            }
        }
        require(independentDirections,"tonal components do not share one common movement");
    }
    {
        ConsoleLinkAudioProcessor p;
        std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
        require(editor->getWidth()==300&&editor->getHeight()==531,"new instances open at compact size");
        editor.reset();p.setEditorWidth(420);
        editor.reset(p.createEditor());require(editor->getWidth()==420,"user editor size remembered");
    }
    // Expanded static banks must contain 64 distinct physical signatures.
    std::vector<std::vector<float>> signatures;
    for(int id=1;id<=64;++id)
    {
        ConsoleLinkAudioProcessor p;set(p,"channelId",static_cast<float>(id));p.prepareToPlay(48000,512);
        juce::AudioBuffer<float> impulse(2,512);impulse.clear();impulse.setSample(0,0,.1f);impulse.setSample(1,0,.1f);
        juce::MidiBuffer midi;p.processBlock(impulse,midi);
        std::vector<float> fingerprint(impulse.getReadPointer(0),impulse.getReadPointer(0)+512);
        for(const auto& previous:signatures)require(previous!=fingerprint,"64 signatures genuinely different");
        signatures.push_back(std::move(fingerprint));
    }
    // Cold silence stays exactly silent even with active random modulation.
    for(double rate:{44100.0,48000.0,96000.0,192000.0})
    {
        ConsoleLinkAudioProcessor p;set(p,"analog",1);p.prepareToPlay(rate,511);
        juce::AudioBuffer<float> silence(2,511);juce::MidiBuffer midi;
        for(int block=0;block<32;++block)
        {
            silence.clear();p.processBlock(silence,midi);
            for(int c=0;c<2;++c)for(int i=0;i<511;++i)require(silence.getSample(c,i)==0,"ANALOG adds no random audio/noise/DC");
        }
    }
    auto dry=render(64,false,true,256),live=render(64,true,true,256);
    double difference=0,sideEnergy=0,midEnergy=0;
    for(size_t i=0;i<live.size()/2;++i)
    {
        difference+=std::abs(live[i]-dry[i]);
        const double side=.5*(live[i]-live[i+live.size()/2]),mid=.5*(live[i]+live[i+live.size()/2]);
        sideEnergy+=side*side;midEnergy+=mid*mid;
    }
    require(difference>.01,"ANALOG works independently of HEAT and Tolerance zero");
    require(sideEnergy>1e-10&&sideEnergy<midEnergy*.0001,"ANALOG produces subtle stereo differences without overwhelming the centre");
    auto coherent=render(64,true,true,256,48000,0);
    for(size_t i=0;i<coherent.size()/2;++i)require(coherent[i]==coherent[i+coherent.size()/2],"zero stereo difference restores coherent L/R");
    auto partition=render(64,true,true,511);
    float blockError=0;for(size_t i=0;i<live.size();++i)blockError=std::max(blockError,std::abs(live[i]-partition[i]));
    require(blockError<1e-7f,"ANALOG trajectory independent of host block size");
    auto unlinked=render(64,true,false,64);double stereoDifference=0;
    for(size_t i=0;i<unlinked.size()/2;++i)stereoDifference+=std::abs(unlinked[i]-unlinked[i+unlinked.size()/2]);
    require(stereoDifference>.001,"unlinked ANALOG has bounded independent R variance");
    require(unlinked==live,"ANALOG stereo differentiation independent of fixed Tolerance link");
    auto other=render(63,true,true,256);double idDifference=0;
    for(size_t i=0;i<other.size();++i)idDifference+=std::abs(other[i]-live[i]);
    require(idDifference>.01,"ANALOG independent per channel ID");
    for(double rate:{44100.0,96000.0,192000.0})
    {auto stress=render(64,true,false,511,rate);require(!stress.empty(),"ANALOG stable at four rates");}

    // The controller publishes before it receives an audio callback.
    {
        ConsoleLinkAudioProcessor controller,channel;
        set(controller,"mode",1);set(controller,"vcaGroup",3);set(channel,"vcaGroup",3);
        require(!channel.getAnalogActive(),"ANALOG defaults off for existing sessions");
        set(controller,"analog",1);require(channel.getAnalogActive(),"VCA ANALOG reaches channels before audio");
        channel.toggleAnalogFromUi();require(!channel.getAnalogActive(),"Channel can exclude ANALOG only");
        channel.toggleAnalogFromUi();require(channel.getAnalogActive(),"Channel can rejoin ANALOG");
        set(controller,"bypassAll",1);require(!channel.getAnalogActive(),"VCA bypass disables ANALOG");
        set(controller,"bypassAll",0);require(channel.getAnalogActive(),"VCA bypass recovery republishes ANALOG");
        set(controller,"analog",0);require(!channel.getAnalogActive(),"VCA ANALOG off reaches channels");
        set(controller,"analog",1);
        juce::AudioBuffer<float> audio(2,16);audio.clear();juce::MidiBuffer midi;
        controller.processBlockBypassed(audio,midi);require(!channel.getAnalogActive(),"host controller bypass disables ANALOG");
    }
    // Saved physical IDs and new controls restore, old state defaults ANALOG off.
    {
        ConsoleLinkAudioProcessor p;set(p,"channelId",64);set(p,"analog",1);
        juce::MemoryBlock state;p.getStateInformation(state);set(p,"channelId",1);set(p,"analog",0);
        p.setStateInformation(state.getData(),static_cast<int>(state.getSize()));
        require(p.apvts.getRawParameterValue("channelId")->load()==64&&p.getAnalogActive(),"ID64 and ANALOG state round trip");
        auto xml=juce::AudioProcessor::getXmlFromBinary(state.getData(),static_cast<int>(state.getSize()));
        auto tree=juce::ValueTree::fromXml(*xml);
        for(const char* key:{"analog","analogExclude"})tree.removeChild(tree.getChildWithProperty("id",key),nullptr);
        tree.getChildWithProperty("id","channelId").setProperty("value",32,nullptr);
        auto oldXml=tree.createXml();juce::MemoryBlock oldState;juce::AudioProcessor::copyXmlToBinary(*oldXml,oldState);
        p.setStateInformation(oldState.getData(),static_cast<int>(oldState.getSize()));
        require(!p.getAnalogActive()&&p.apvts.getRawParameterValue("channelId")->load()==32,"legacy state retains ID and defaults ANALOG off");
    }
    // Many on/off transitions must be finite and return to the exact dry path.
    {
        ConsoleLinkAudioProcessor p,reference;set(p,"tolerance",0);set(reference,"tolerance",0);
        p.prepareToPlay(48000,256);reference.prepareToPlay(48000,256);
        juce::AudioBuffer<float> a(2,256),b(2,256);juce::MidiBuffer midi;float lastResidual=0,maxChange=0;
        for(int block=0;block<600;++block)
        {
            set(p,"analog",block<500&&((block/50)%2)?1.0f:0.0f);
            for(int c=0;c<2;++c)for(int n=0;n<256;++n)
            {const float x=.2f*static_cast<float>(std::sin((block*256+n)*997.0*juce::MathConstants<double>::twoPi/48000));a.setSample(c,n,x);b.setSample(c,n,x);}
            p.processBlock(a,midi);reference.processBlock(b,midi);
            for(int n=0;n<256;++n)
            {const float residual=a.getSample(0,n)-b.getSample(0,n);require(std::isfinite(residual),"toggle output finite");maxChange=std::max(maxChange,std::abs(residual-lastResidual));lastResidual=residual;}
            if(block>550)for(int c=0;c<2;++c)for(int n=0;n<256;++n)require(a.getSample(c,n)==b.getSample(c,n),"ANALOG bypass returns exactly to unmodified path");
        }
        require(maxChange<.002f,"ANALOG toggles smoothly");
    }
    std::cout<<"PASS ANALOG: bounded subtle drift/independent component timing; 64 unique signatures; zero noise; independent IDs/LR; block partition; 4 rates; controller/local exclude/host bypass; old/new state; smooth toggles\n";
}

void writeAnalogOffReference(const juce::String& path)
{
    juce::FileOutputStream stream{juce::File(path)};require(stream.openedOk(),"reference output opens");
    stream.setPosition(0);stream.truncate();
    for(double rate:{48000.0,96000.0})for(int id=1;id<=32;++id)for(int link=0;link<2;++link)for(float tolerance:{0.0f,100.0f,200.0f})
    {
        ConsoleLinkAudioProcessor p;set(p,"channelId",static_cast<float>(id));set(p,"lrLink",static_cast<float>(link));set(p,"tolerance",tolerance);
        p.prepareToPlay(rate,256);juce::AudioBuffer<float> audio(2,256);juce::MidiBuffer midi;
        for(int block=0;block<16;++block)
        {
            for(int c=0;c<2;++c)for(int i=0;i<256;++i)
            {const double t=(block*256+i)/rate;audio.setSample(c,i,static_cast<float>(.2*std::sin(t*997*juce::MathConstants<double>::twoPi)+.1*std::sin(t*8039*juce::MathConstants<double>::twoPi)));}
            p.processBlock(audio,midi);
            for(int c=0;c<2;++c)require(stream.write(audio.getReadPointer(c),256*sizeof(float)),"reference render written");
        }
    }
    std::cout<<"384 legacy reference cases written\n";
}

void analogBenchmark()
{
    std::cout<<"instances,analog_off_ms,analog_on_ms,extra_percent,single_core_off_percent,single_core_on_percent\n";
    for(int count:{1,32,64})
    {
        std::vector<std::unique_ptr<ConsoleLinkAudioProcessor>> channels;
        for(int i=0;i<count;++i)
        {auto p=std::make_unique<ConsoleLinkAudioProcessor>();set(*p,"channelId",static_cast<float>(i+1));p->prepareToPlay(48000,256);channels.push_back(std::move(p));}
        juce::AudioBuffer<float> fixture(2,256),audio(2,256);juce::MidiBuffer midi;
        for(int c=0;c<2;++c)for(int n=0;n<256;++n)fixture.setSample(c,n,.2f*std::sin(n*.13f));
        std::array<std::vector<double>,2> timings;
        constexpr int blocks=256;
        for(int round=0;round<6;++round)for(int order=0;order<2;++order)
        {
            const int enabled=(round+order)%2;
            for(auto& p:channels)set(*p,"analog",static_cast<float>(enabled));
            for(int warm=0;warm<8;++warm)for(auto& p:channels){audio.makeCopyOf(fixture,true);p->processBlock(audio,midi);}
            const auto start=std::chrono::steady_clock::now();
            for(int block=0;block<blocks;++block)for(auto& p:channels){audio.makeCopyOf(fixture,true);p->processBlock(audio,midi);}
            const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            timings[static_cast<size_t>(enabled)].push_back(ms);
        }
        for(auto& times:timings)std::sort(times.begin(),times.end());
        const double off=(timings[0][2]+timings[0][3])*.5,on=(timings[1][2]+timings[1][3])*.5;
        const double audioMs=1000.0*blocks*256/48000;
        std::cout<<count<<','<<off<<','<<on<<','<<(on/off-1)*100<<','<<off/audioMs*100<<','<<on/audioMs*100<<'\n';
    }
}
