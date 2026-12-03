// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#include "rigshaker.h"
#if defined(Q_OS_WIN) && defined(CHIAKI_GUI_ENABLE_SDL_GAMECONTROLLER)
#include <QSettings>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QVBoxLayout>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QPushButton>
#include <QLabel>
#include <QMessageBox>
#include <QTimer>
#include <QElapsedTimer>
#include <QSet>
#include <QApplication>
#include <cmath>
#include <memory>
#include <QVariant>

namespace {
constexpr int rate=48000,bytesPerMs=rate*4/1000;
const char *group="RigBassShakerV1/";
QString key(const char *s){return QString::fromLatin1(group)+QString::fromLatin1(s);}
double bounded(const QVariant &v,double fallback,double lo,double hi){
    bool ok=false;const double d=v.toDouble(&ok);
    return ok&&std::isfinite(d)?std::clamp(d,lo,hi):fallback;
}
}
RigShaker::Config RigShaker::Load(){
    QSettings s("Chiaki","ChiakiRig");Config c;
    c.enabled=s.value(key("enabled"),false).toBool();c.device=s.value(key("device")).toString();
    c.classic=s.value(key("classic"),true).toBool();
    c.dsp.mode=std::clamp(s.value(key("mode"),1).toInt(),0,1);
    c.dsp.routing=std::clamp(s.value(key("routing"),0).toInt(),0,3);
    c.dsp.low=bounded(s.value(key("low"),15),15,10,60);
    c.dsp.high=bounded(s.value(key("high"),100),100,30,200);
    c.dsp.high=(std::max)(c.dsp.high,c.dsp.low+5);
    c.dsp.carrier=bounded(s.value(key("carrier"),45),45,20,100);
    c.dsp.gain=bounded(s.value(key("gain"),4),4,1,30);
    c.dsp.limit=bounded(s.value(key("limit"),15),15,0,50);
    return c;
}
void RigShaker::Save(const Config &c){
    QSettings s("Chiaki","ChiakiRig");
    s.setValue(key("enabled"),c.enabled);s.setValue(key("device"),c.device);
    s.setValue(key("classic"),c.classic);s.setValue(key("mode"),c.dsp.mode);
    s.setValue(key("routing"),c.dsp.routing);s.setValue(key("low"),c.dsp.low);
    s.setValue(key("high"),c.dsp.high);s.setValue(key("carrier"),c.dsp.carrier);
    s.setValue(key("gain"),c.dsp.gain);s.setValue(key("limit"),c.dsp.limit);s.sync();
}
bool RigShaker::Enabled(){return Load().enabled;}
bool RigShaker::SelfTest(){return RigShakerCore::SelfTest();}
RigShaker::RigShaker():RigShaker(Load()){}
RigShaker::RigShaker(const Config &c):config(c),core(c.dsp){}
RigShaker::~RigShaker(){Close();}
bool RigShaker::Open(){
    if(audio)return true;
    if(fault)return false;
    auto fail=[&](const QString &reason){Close();fault=true;status=reason;return false;};
    if(config.device.isEmpty())return fail("Choose a dedicated playback device in F8");
    if(SDL_InitSubSystem(SDL_INIT_AUDIO)<0)return fail("Audio init failed: "+QString::fromUtf8(SDL_GetError()));
    audioInit=true;
    int matches=0;
    for(int i=0;i<SDL_GetNumAudioDevices(0);++i){
        const char *name=SDL_GetAudioDeviceName(i,0);
        if(name && QString::fromUtf8(name)==config.device)++matches;
    }
    if(matches!=1)return fail("Selected playback device missing or ambiguous; never falling back to default");
    SDL_AudioSpec want{},got{};
    want.freq=rate;want.format=AUDIO_S16SYS;want.channels=2;want.samples=256;
    audio=SDL_OpenAudioDevice(config.device.toUtf8().constData(),0,&want,&got,0);
    if(!audio)return fail("Audio open failed: "+QString::fromUtf8(SDL_GetError()));
    if(got.freq!=rate || got.format!=AUDIO_S16SYS || got.channels!=2)return fail("48 kHz stereo PCM not available");
    core.Reset();clock.start();lastNs=0;remainder=0;
    SDL_PauseAudioDevice(audio,0);status="Audio open / waiting for haptics";return true;
}
void RigShaker::Close(){
    if(audio){SDL_ClearQueuedAudio(audio);SDL_CloseAudioDevice(audio);audio=0;}
    if(audioInit){SDL_QuitSubSystem(SDL_INIT_AUDIO);audioInit=false;}
    core.Reset();clock.invalidate();lastNs=0;remainder=0;source="none";
}
bool RigShaker::Queue(const std::vector<int16_t> &samples){
    if(!audio || samples.empty())return bool(audio);
    if(SDL_GetAudioDeviceStatus(audio)==SDL_AUDIO_STOPPED){
        Close();fault=true;status="Playback device stopped; reopen F8 to retry";return false;
    }
    auto queued=SDL_GetQueuedAudioSize(audio);
    if(queued+samples.size()*sizeof(int16_t)>bytesPerMs*70u){
        SDL_ClearQueuedAudio(audio);++overruns;queued=0;
    }
    // Prime the device with 12 ms of silence after an underrun; prevents short
    // PCM bursts from being chopped by the audio callback without adding a backlog.
    if(!queued){
        const std::array<int16_t,rate*12/1000*2> silence{};
        if(SDL_QueueAudio(audio,silence.data(),Uint32(silence.size()*sizeof(int16_t)))<0){
            const QString error=QString::fromUtf8(SDL_GetError());Close();fault=true;status="Audio prime failed: "+error;return false;
        }
    }
    for(auto v:samples)peak=(std::max)(peak,std::abs(double(v)/32767.0));
    if(SDL_QueueAudio(audio,samples.data(),Uint32(samples.size()*sizeof(int16_t)))<0){
        const QString error=QString::fromUtf8(SDL_GetError());
        Close();fault=true;status="Audio queue failed: "+error;return false;
    }
    frames+=samples.size()/2;
    return true;
}
void RigShaker::Update(const std::vector<uint8_t> &pcm,const RigHapticSignal::RawStatus &raw,bool active){
    if(!active){if(audio)Close();if(!fault)status="Paused (stream inactive)";return;}
    if(!Open())return;
    const auto now=clock.nsecsElapsed();
    const double dt=(now-lastNs)/1e9;lastNs=now;
    // Do not catch up on a stalled GUI or replay old audio.
    if(dt>0.08){SDL_ClearQueuedAudio(audio);core.Reset();remainder=0;}
    const double exact=std::clamp(dt,0.0,0.04)*3000.0+remainder;
    const auto due=size_t(exact);remainder=exact-due;
    const double pcmLevel=raw.pcmFresh?raw.pcmRms:0;
    const double rumbleLevel=config.classic&&raw.rumbleFresh?raw.rumbleLevel:0;
    if(!pcm.empty())++pcmPackets;
    const bool classic=rumbleLevel>0.0001 && pcmLevel<=0.0001;
    const QString nextSource=config.dsp.mode==0 && !classic?"Original PCM":classic?"Classic rumble carrier":"PCM envelope carrier";
    if(source!=nextSource){
        // In carrier mode PCM and classic rumble drive the same oscillator;
        // switching input must not reset its phase or flush the audio queue.
        if(config.dsp.mode==0){SDL_ClearQueuedAudio(audio);core.Reset();}
        source=nextSource;
    }
    std::vector<int16_t> samples;
    if(config.dsp.mode==0 && !classic){
        if(!pcm.empty())samples=core.Waveform(pcm);
        else if(!raw.pcmFresh){SDL_ClearQueuedAudio(audio);core.Reset();}
    }else{
        samples=core.Carrier(due,(std::max)(rumbleLevel,pcmLevel),config.dsp.carrier);
    }
    if(Queue(samples))status=(pcmLevel>0.0001 || rumbleLevel>0.0001)?"Audio open / signal":"Audio open / silent";
}
QString RigShaker::Diagnostics() const{
    return QString("Bass Shaker: %1 | %2\nShaker source: %3 | peak %6% | queue %7 ms\nPCM batches %4 | audio frames %5 | overruns %8")
        .arg(status,config.device).arg(source).arg(pcmPackets).arg(frames).arg(peak*100,0,'f',1)
        .arg(audio?SDL_GetQueuedAudioSize(audio)/bytesPerMs:0).arg(overruns);
}
void RigShaker::Configure(QWidget *parent){
    Config saved=Load();
    QDialog dlg(parent);dlg.setWindowTitle("PS5 Haptics - Bass Shaker");dlg.resize(720,460);
    auto *layout=new QVBoxLayout(&dlg);auto *form=new QFormLayout;layout->addLayout(form);
    auto *hint=new QLabel("Sweet spot mode uses a clean sine at your selected frequency (clamped to the high/low-pass range), with gain applied to its amplitude before synthesis. Original mode retains frequencies with a linked limiter. Direct soundcard output of PS5 controller haptics only (not the game soundtrack). Use a dedicated playback endpoint connected to a bass-shaker amplifier. No SimHub, TRUEFORCE or Motion required. Start with low amplifier volume. Do not select your speakers or a device already used by ShakeIt.");hint->setWordWrap(true);layout->addWidget(hint);
    auto *enabled=new QCheckBox("Enable Bass Shaker automatically in focused stream");enabled->setChecked(saved.enabled);form->addRow(enabled);
    auto *device=new QComboBox;auto *refresh=new QPushButton("Refresh playback devices");
    form->addRow("Dedicated playback device",device);form->addRow(refresh);
    auto *mode=new QComboBox;mode->addItems({"Original PS5 waveform (band-pass + limiter)","Sweet spot / clean fixed bass carrier"});mode->setCurrentIndex(saved.dsp.mode);form->addRow("Signal mode",mode);
    auto *routing=new QComboBox;routing->addItems({"Mono on both channels","Stereo left / right","Left output only","Right output only"});routing->setCurrentIndex(saved.dsp.routing);form->addRow("Output channels",routing);
    auto *classic=new QCheckBox("Use classic PS5 rumble if no nonzero PCM");classic->setChecked(saved.classic);form->addRow(classic);
    auto spin=[&](const QString &label,double lo,double hi,double value,const QString &suffix){
        auto *w=new QDoubleSpinBox;w->setRange(lo,hi);w->setDecimals(1);w->setSingleStep(1);w->setValue(value);w->setSuffix(suffix);form->addRow(label,w);return w;
    };
    auto *low=spin("High-pass (remove DC / very low bass)",10,60,saved.dsp.low," Hz");
    auto *high=spin("Low-pass",30,200,saved.dsp.high," Hz");
    auto *carrier=spin("Sweet spot / classic rumble frequency",20,100,saved.dsp.carrier," Hz");
    auto *sweet=new QPushButton("Sweet spot preset: 27-35 Hz / 34 Hz");form->addRow(sweet);
    QObject::connect(sweet,&QPushButton::clicked,&dlg,[&]{mode->setCurrentIndex(1);low->setValue(27);high->setValue(35);carrier->setValue(34);});
    auto *gain=spin("Input signal gain",1,30,saved.dsp.gain," x");
    auto *limit=spin("Digital output ceiling (not amplifier power)",0,50,saved.dsp.limit," %");
    auto *test=new QPushButton("Test selected audio output (1 second, max 5%)");layout->addWidget(test);
    auto *status=new QLabel("Select a dedicated audio device. Test at low amplifier volume.");status->setWordWrap(true);status->setTextInteractionFlags(Qt::TextSelectableByMouse);layout->addWidget(status);
    auto enumerate=[&](const QString &wanted){
        device->clear();device->addItem("Select dedicated playback device...",QString());
        if(SDL_InitSubSystem(SDL_INIT_AUDIO)<0){status->setText("Audio init failed: "+QString::fromUtf8(SDL_GetError()));return;}
        QSet<QString> seen;
        for(int i=0;i<SDL_GetNumAudioDevices(0);++i){const char *n=SDL_GetAudioDeviceName(i,0);if(n && *n){QString name=QString::fromUtf8(n);if(!seen.contains(name)){seen.insert(name);device->addItem(name,name);}}}
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        if(!wanted.isEmpty() && device->findData(wanted)<0)device->addItem(wanted+" (unavailable)",wanted);
        const int index=device->findData(wanted);if(index>=0)device->setCurrentIndex(index);
    };
    enumerate(saved.device);
    QObject::connect(refresh,&QPushButton::clicked,&dlg,[&]{enumerate(device->currentData().toString());});
    auto read=[&]{
        Config c;c.enabled=enabled->isChecked();c.device=device->currentData().toString();c.classic=classic->isChecked();
        c.dsp.mode=mode->currentIndex();c.dsp.routing=routing->currentIndex();
        c.dsp.low=low->value();c.dsp.high=(std::max)(high->value(),c.dsp.low+5);
        c.dsp.carrier=std::clamp(carrier->value(),c.dsp.low,c.dsp.high);c.dsp.gain=gain->value();c.dsp.limit=limit->value();return c;
    };
    std::unique_ptr<RigShaker> probe;QElapsedTimer testTime;
    QTimer timer;timer.setInterval(8);timer.setTimerType(Qt::PreciseTimer);
    auto stop=[&]{
        timer.stop();if(probe){status->setText(probe->Diagnostics());probe.reset();}
        test->setText("Test selected audio output (1 second, max 5%)");
        device->setEnabled(true);refresh->setEnabled(true);
    };
    QObject::connect(test,&QPushButton::clicked,&dlg,[&]{
        if(timer.isActive()){stop();return;}
        Config c=read();if(c.device.isEmpty()||c.dsp.limit<=0){status->setText("Choose a device and nonzero ceiling first.");return;}
        if(QMessageBox::question(&dlg,"Low-level bass test","Turn the dedicated amplifier down first. Stop competing audio/shaker senders. Play a short low-level test tone?")!=QMessageBox::Yes)return;
        c.dsp.mode=1;c.dsp.gain=1;c.dsp.limit=(std::min)(5.0,c.dsp.limit);c.classic=true;
        probe.reset(new RigShaker(c));
        if(!probe->Open()){stop();return;}
        testTime.start();test->setText("Stop test");device->setEnabled(false);refresh->setEnabled(false);timer.start();
    });
    QObject::connect(&timer,&QTimer::timeout,&dlg,[&]{
        if(!probe || !dlg.isActiveWindow() || testTime.elapsed()>=1000){stop();return;}
        RigHapticSignal::RawStatus raw;
        raw.rumbleFresh=true;
        raw.rumbleLevel=std::clamp((std::min)(testTime.elapsed(),1000-testTime.elapsed())/100.0,0.0,1.0);
        probe->Update({},raw,true);status->setText(probe->Diagnostics());
        if(probe->fault)stop();
    });
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel);layout->addWidget(buttons);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dlg,[&]{
        if(enabled->isChecked() && device->currentData().toString().isEmpty()){status->setText("Select the dedicated playback device first.");return;}
        if(high->value()<=low->value()){status->setText("Low-pass must be above high-pass.");return;}
        dlg.accept();
    });
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
    QObject::connect(&dlg,&QDialog::finished,&dlg,[&](int){stop();});
    if(dlg.exec()==QDialog::Accepted)Save(read());
}
#endif
