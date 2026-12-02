// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
// Isolated audio source for a separately installed TF4ALL per-process capture.
// No joystick, haptic, HID, DirectInput or Logitech SDK device access.
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <QApplication>
#include <QDialog>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QComboBox>
#include <QPushButton>
#include <QSpinBox>
#include <QMessageBox>
#include <QSettings>
#include <QUdpSocket>
#include <QHostAddress>
#include <QElapsedTimer>
#include <QTimer>
#include <QByteArray>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <array>
#include <cstring>

int main(int argc,char **argv)
{
    QApplication app(argc,argv);
    SDL_SetMainReady();
    if(SDL_Init(SDL_INIT_AUDIO)<0){
        QMessageBox::critical(nullptr,"Chiaki TRUEFORCE audio helper",QString::fromUtf8(SDL_GetError()));return 1;
    }
    QDialog dlg;
    dlg.setWindowTitle("Chiaki TRUEFORCE audio helper");
    dlg.resize(650,300);
    auto *layout=new QVBoxLayout(&dlg);
    auto *intro=new QLabel("This separate process plays only original PS5 haptics, not game sound. Choose a virtual playback device, never your speakers. In TF4ALL set the per-game Audio Capture executable to chiaki-rig-haptics.exe. Start with low wheel gain and check steering centering. This helper does not control any wheel directly.");
    intro->setWordWrap(true);layout->addWidget(intro);
    auto *devices=new QComboBox;
    devices->addItem("Select virtual playback device...",QString());
    QSettings settings("Chiaki","ChiakiRigHapticAudio");
    const auto previous=settings.value("device").toString();
    for(int i=0;i<SDL_GetNumAudioDevices(0);++i){
        const char *name=SDL_GetAudioDeviceName(i,0);
        if(name && *name)devices->addItem(QString::fromUtf8(name),QString::fromUtf8(name));
    }
    const int selected=devices->findData(previous);
    if(selected>0)devices->setCurrentIndex(selected);
    layout->addWidget(devices);
    auto *row=new QHBoxLayout;
    auto *gain=new QSpinBox;gain->setRange(0,10);gain->setSuffix(" %");
    gain->setValue(std::clamp(settings.value("gain",5).toInt(),0,10));
    row->addWidget(new QLabel("Source amplitude limit"));row->addWidget(gain);row->addStretch();
    auto *start=new QPushButton("Start");row->addWidget(start);
    auto *stop=new QPushButton("Stop");row->addWidget(stop);stop->setEnabled(false);
    layout->addLayout(row);
    auto *status=new QLabel("Stopped. UDP 127.0.0.1:30790.");
    status->setWordWrap(true);layout->addWidget(status);layout->addStretch();
    QUdpSocket socket;
    if(!socket.bind(QHostAddress::LocalHost,30790,QUdpSocket::DontShareAddress)){
        QMessageBox::critical(&dlg,"UDP receiver","Cannot bind UDP 30790. Close any other helper. "+socket.errorString());
        SDL_Quit();return 1;
    }
    SDL_AudioDeviceID audio=0;
    SDL_AudioStream *resampler=nullptr;
    QElapsedTimer last,ui;
    quint64 packets=0;
    QElapsedTimer ackClock;
    double peak=0;
    std::array<double,2> xprev{},yprev{};
    auto clear=[&]{
        if(audio)SDL_ClearQueuedAudio(audio);
        if(resampler)SDL_AudioStreamClear(resampler);
        xprev={};yprev={};last.invalidate();peak=0;
    };
    auto closeAudio=[&]{
        clear();
        if(resampler){SDL_FreeAudioStream(resampler);resampler=nullptr;}
        if(audio){SDL_CloseAudioDevice(audio);audio=0;}
        devices->setEnabled(true);start->setEnabled(true);stop->setEnabled(false);
        status->setText("Stopped. No PCM output.");
    };
    QObject::connect(stop,&QPushButton::clicked,&dlg,closeAudio);
    QObject::connect(start,&QPushButton::clicked,&dlg,[&]{
        if(audio)return;
        const QString name=devices->currentData().toString();
        if(name.isEmpty()){
            status->setText("Select an explicit virtual playback device first.");return;
        }
        SDL_AudioSpec want{},got{};
        want.freq=48000;want.format=AUDIO_S16LSB;want.channels=2;want.samples=256;
        audio=SDL_OpenAudioDevice(name.toUtf8().constData(),0,&want,&got,0);
        if(!audio){status->setText("Audio open failed: "+QString::fromUtf8(SDL_GetError()));return;}
        resampler=SDL_NewAudioStream(AUDIO_S16LSB,2,3000,got.format,got.channels,got.freq);
        if(!resampler){const auto error=QString::fromUtf8(SDL_GetError());closeAudio();status->setText("Resampler failed: "+error);return;}
        if(got.freq!=48000 || got.format!=AUDIO_S16LSB || got.channels!=2){
            closeAudio();status->setText("Unexpected output format. Select a 48 kHz stereo virtual device.");return;
        }
        packets=0;clear();ui.start();SDL_PauseAudioDevice(audio,0);
        settings.setValue("device",name);settings.setValue("gain",gain->value());settings.sync();
        devices->setEnabled(false);start->setEnabled(false);stop->setEnabled(true);
        status->setText("Audio device open. Waiting for Chiaki haptics on UDP 30790.");
    });
    QObject::connect(gain,&QSpinBox::valueChanged,&dlg,[&](int value){
        settings.setValue("gain",value);
        clear(); // discard buffered samples at the old amplitude
    });
    QTimer poll;poll.setTimerType(Qt::PreciseTimer);poll.setInterval(8);
    QObject::connect(&poll,&QTimer::timeout,&dlg,[&]{
        if(last.isValid() && last.elapsed()>100)clear();
        // Keep only recent data, never let a stalled consumer build a backlog.
        int handled=0;
        while(socket.hasPendingDatagrams() && handled++<128){
            std::array<char,484> packet{};
            const qint64 expected=socket.pendingDatagramSize();
            QHostAddress from;quint16 port=0;
            const auto n=socket.readDatagram(packet.data(),packet.size(),&from,&port);
            if(n!=expected || n<4 || n>484 || (n-4)%4 || std::memcmp(packet.data(),"CTF1",4) || from!=QHostAddress::LocalHost)continue;
            if(!ackClock.isValid() || ackClock.elapsed()>=250){QByteArray ack("CTA1",4);ack.append(char(audio?1:0));socket.writeDatagram(ack,from,port);ackClock.restart();}
            if(!audio || !resampler)continue;
            if(n==4){clear();continue;}
            if(SDL_GetQueuedAudioSize(audio)>48000u*4u*60u/1000u)clear();
            ++packets;last.restart();
            // DC blocker (20 Hz) and an explicit low source-amplitude ceiling.
            // Keep both channels intact; TF4ALL owns the audio-to-wheel DSP.
            std::array<int16_t,240> samples{};
            const double level=gain->value()/100.0;
            for(int i=0;i<(n-4)/2;++i){
                const unsigned lo=uint8_t(packet[4+2*i]),hi=uint8_t(packet[5+2*i]);
                const unsigned u=lo|(hi<<8);
                const double x=(u>=32768?int(u)-65536:int(u))/32768.0;
                const int ch=i%2;
                const double y=0.959*(yprev[ch]+x-xprev[ch]);
                xprev[ch]=x;yprev[ch]=y;
                const double v=std::clamp(y,-1.0,1.0)*level;
                peak=(std::max)(peak,std::abs(v));
                samples[i]=int16_t(std::lround(v*32767));
            }
            if(SDL_AudioStreamPut(resampler,samples.data(),int(n-4))<0){
                const auto e=QString::fromUtf8(SDL_GetError());closeAudio();status->setText("Audio stream failed: "+e);break;
            }
            std::array<uint8_t,8192> converted{};
            while(SDL_AudioStreamAvailable(resampler)>0){
                int got=SDL_AudioStreamGet(resampler,converted.data(),int(converted.size()));
                if(got<=0)break;
                if(SDL_QueueAudio(audio,converted.data(),Uint32(got))<0){
                    const auto e=QString::fromUtf8(SDL_GetError());closeAudio();status->setText("Audio queue failed: "+e);break;
                }
                if(SDL_GetQueuedAudioSize(audio)>48000u*4u*80u/1000u){clear();break;}
            }
        }
        if(audio && ui.elapsed()>=250){
            const auto state=last.isValid()?"Receiving PS5 haptic PCM":"Waiting / output silent";
            status->setText(QString("%1 | packets: %2 | peak: %3% | queued: %4 ms")
                .arg(state).arg(packets).arg(100*peak,0,'f',1).arg(SDL_GetQueuedAudioSize(audio)/192));
            peak=0;ui.restart();
        }
    });
    poll.start();
    const int result=dlg.exec();
    poll.stop();closeAudio();SDL_Quit();return result==QDialog::Accepted?0:0;
}
