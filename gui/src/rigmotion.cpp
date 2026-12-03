// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#include "rigmotion.h"
#include <QSettings>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDir>
#include <QFileDialog>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QPushButton>
#include <QLineEdit>
#include <QLabel>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QScrollArea>
#include <QDataStream>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QHostAddress>
#include <QDateTime>
#include <QMessageBox>
#include <QFileInfo>
#include <QLocale>
#include <QDebug>
#include <QProcess>
#include <QPointer>
#include <QCoreApplication>
#include <QSaveFile>
#include <QTimer>
#include <QDesktopServices>
#include <QUrl>
namespace {
struct Setting {const char *key,*label;double RigMotionConfig::*member,lo,hi,step;};
const Setting settings[]={
    {"gasPitch","Gas pitch (deg)",&RigMotionConfig::gasPitch,-5,5,0.1},
    {"brakePitch","Brake pitch (deg)",&RigMotionConfig::brakePitch,-5,5,0.1},
    {"steerRoll","Steering roll (deg)",&RigMotionConfig::steerRoll,-5,5,0.1},
    {"steerFullDegrees","Full roll at wheel angle (+/- deg)",&RigMotionConfig::steerFullDegrees,5,1080,5},
    {"gasFullPercent","Full gas cue at pedal (%)",&RigMotionConfig::gasFullPercent,5,100,5},
    {"brakeFullPercent","Full brake cue at pedal (%)",&RigMotionConfig::brakeFullPercent,5,100,5},
    {"gasReturnMs","Gas return to center (~95%, ms)",&RigMotionConfig::gasReturnMs,150,10000,100},
    {"brakeReturnMs","Brake return to center (~95%, ms)",&RigMotionConfig::brakeReturnMs,150,10000,100},
    {"pitchSmooth","Pitch smoothing (ms)",&RigMotionConfig::pitchSmooth,20,1500,10},
    {"rollSmooth","Roll smoothing (ms)",&RigMotionConfig::rollSmooth,20,1500,10},
    {"delay","Throttle time before road feel (s)",&RigMotionConfig::delay,0,60,0.5},
    {"ramp","Road strength ramp (s)",&RigMotionConfig::ramp,0.1,30,0.5},
    {"roadMax","Random heave max (m/s2)",&RigMotionConfig::roadMax,0,1.5,0.05},
    {"roadInterval","Random update interval (ms)",&RigMotionConfig::roadInterval,80,1500,10},
    {"lowHz","Haptic band from (Hz)",&RigMotionConfig::lowHz,25,975,25},
    {"highHz","Haptic band to (Hz)",&RigMotionConfig::highHz,25,1000,25},
    {"threshold","Band RMS trigger (%)",&RigMotionConfig::threshold,0.001,0.5,0.005},
    {"bandShare","Minimum band energy share (%)",&RigMotionConfig::bandShare,0,100,5},
    {"impactMax","Haptic heave max (m/s2)",&RigMotionConfig::impactMax,0,1.5,0.05},
    {"cooldown","Impact cooldown (ms)",&RigMotionConfig::cooldown,150,3000,25},
    {"impactMs","Impact duration (ms)",&RigMotionConfig::impactMs,80,600,10},
    {"heaveSmooth","Random road smoothing (ms)",&RigMotionConfig::heaveSmooth,20,1000,10},
    {"impactSmooth","Haptic heave smoothing (ms)",&RigMotionConfig::impactSmooth,5,200,5},
    {"heaveGain","Haptic signal gain (x)",&RigMotionConfig::heaveGain,1,50,1},
    {"rumbleHz","Continuous actuator vibration (Hz)",&RigMotionConfig::rumbleHz,1,5,0.5},
    {"heaveLimit","Combined heave hard limit (m/s2)",&RigMotionConfig::heaveLimit,0,2,0.05}
};
QString key(const char *s){return "RigMotionV1/"+QString::fromLatin1(s);}
RigMotionConfig loadConfig(){
    QSettings s("Chiaki","ChiakiRig");RigMotionConfig c;
    for(const auto &item:settings) {
        double v=s.value(key(item.key),c.*item.member).toDouble();
        if(std::isfinite(v))c.*item.member=std::clamp(v,item.lo,item.hi);
    }
    c.randomRoad=s.value(key("road"),false).toBool();
    c.heaveEnabled=s.value(key("heaveEnabled"),true).toBool();
    c.rumbleTrigger=s.value(key("rumble"),false).toBool();
    c.pedalWashout=s.value(key("pedalWashout"),true).toBool();
    c.allFrequencies=s.value(key("allFrequencies"),true).toBool();
    c.classicRumble=s.value(key("classicRumble"),true).toBool();
    c.continuousRumble=s.value(key("continuousRumble"),true).toBool();
    if(c.highHz<c.lowHz)c.highHz=c.lowHz;
    return c;
}
const QStringList fields={"PitchDegrees","RollDegrees","LocalHeaveMs2"};
const QString profileId="a3b8c5e1-7f42-4a69-9d26-e53b107c8f94";
constexpr quint16 profilePort=30789;
QPointer<QProcess> setupProcess;
QString setupStatus="Motion profile not yet registered";
bool writeAtomic(const QString &path,const QByteArray &data) {
    QSaveFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(data)==data.size() && f.commit();
}
}
QString RigMotion::ProfilePath(){
    const QString local=qEnvironmentVariable("LOCALAPPDATA");
    if(local.isEmpty())return {};
    return QDir(local).filePath("ChiakiRig/SimHub/ChiakiRig.simdef");
}
RigMotion::Contract RigMotion::ReadContract(const QString &path){
    QFile f(path);if(!f.open(QIODevice::ReadOnly)||f.size()>1024*1024)return {};
    auto bytes=f.readAll();if(bytes.startsWith("\xef\xbb\xbf"))bytes.remove(0,3);
    const auto doc=QJsonDocument::fromJson(bytes).object();
    const auto d=doc.value("TelemetryDefinition").toObject();const auto a=d.value("Fields").toArray();
    if(doc.value("UniqueId").toString().compare(profileId,Qt::CaseInsensitive)!=0 ||
       a.size()!=fields.size() || d.value("ProtocolVersion").toInt()!=1)return {};
    for(int i=0;i<a.size();++i){auto o=a[i].toObject();if(o.value("FieldType").toString()!=fields[i]||o.value("TypeName").toString()!="StandardField")return {};}
    bool detectsChiaki=false;
    for(const auto &item:doc.value("DetectionProcesses").toArray())
        if(item.toObject().value("ProcessName").toString().compare("chiaki",Qt::CaseInsensitive)==0)detectsChiaki=true;
    if(!detectsChiaki)return {};
    double game=doc.value("GameSignature").toDouble(),sig=doc.value("TelemetrySignature").toDouble();
    int port=doc.value("DefaultUDPPort").toInt(),maj=d.value("LayoutMajorVersion").toInt(),min=d.value("LayoutMinorVersion").toInt();
    if(game<=0||game>4294967295.0||sig<=0||sig>4294967295.0||port!=profilePort||maj!=1||min!=0)return {};
    return {quint32(game),quint32(sig),quint16(maj),quint16(min),quint16(port),int(a.size()),path};
}
bool RigMotion::RegisterLink(const QString &path) {
    if(!ReadContract(path).fields)return false;
    const QString local=qEnvironmentVariable("LOCALAPPDATA");
    if(local.isEmpty())return false;
    const QString dir=QDir(local).filePath("SimHub/ExternalSims/Registrations");
    if(!QDir().mkpath(dir))return false;
    const auto link=QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()).toUtf8();
    const QString linkPath=QDir(dir).filePath(profileId+".shlink");
    QFile old(linkPath);
    bool linkOk=false;
    if(old.open(QIODevice::ReadOnly)){linkOk=old.readAll()==link;old.close();}
    if(!linkOk)linkOk=writeAtomic(linkPath,link);
    // SimHub's documented Definitions folder also discovers external games
    // without depending on the link extension supported by a given version.
    const QString managed=QDir(local).filePath("SimHub/ExternalSims/Definitions/ChiakiRigMotion");
    if(!QDir().mkpath(managed))return false;
    QFile src(path);if(!src.open(QIODevice::ReadOnly))return false;
    const auto definition=src.readAll();
    const QString copy=QDir(managed).filePath("ChiakiRig.simdef");
    QFile previous(copy);bool same=false;
    if(previous.open(QIODevice::ReadOnly)){same=previous.readAll()==definition;previous.close();}
    return linkOk && (same || writeAtomic(copy,definition));
}
void RigMotion::RegisterProfile(){
#if defined(Q_OS_WIN)
    const QString path=ProfilePath();
    if(path.isEmpty()){setupStatus="LOCALAPPDATA is unavailable";return;}
    if(ReadContract(path).fields){
        setupStatus=RegisterLink(path)?"Chiaki Rig Motion (PS5) registered - UDP 30789":"Could not write Chiaki's SimHub registration";
        return;
    }
    if(setupProcess)return;
    const QString root=QFileInfo(path).absolutePath();
    if(!QDir().mkpath(root)){setupStatus="Cannot create Chiaki profile directory";return;}
    QFile resource(":/rig/RegisterChiakiMotion.ps1");
    const QString script=QDir(root).filePath("RegisterChiakiMotion.ps1");
    if(!resource.open(QIODevice::ReadOnly)||!writeAtomic(script,resource.readAll())){
        setupStatus="Cannot extract the built-in SimHub setup script";return;
    }
    const QString systemRoot=qEnvironmentVariable("SystemRoot");
    if(systemRoot.isEmpty()){setupStatus="Windows SystemRoot is unavailable";return;}
    const QString ps=QDir(systemRoot).filePath("System32/WindowsPowerShell/v1.0/powershell.exe");
    auto *proc=new QProcess(QCoreApplication::instance());
    setupProcess=proc;
    proc->setProgram(ps);
    proc->setArguments({"-NoLogo","-NoProfile","-NonInteractive","-ExecutionPolicy","Bypass","-File",QDir::toNativeSeparators(script),"-DefinitionPath",QDir::toNativeSeparators(path)});
    proc->setProcessChannelMode(QProcess::MergedChannels);
    setupStatus="Generating Chiaki profile with installed SimHub...";
    QObject::connect(proc,&QProcess::errorOccurred,proc,[proc](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart){
            setupStatus="SimHub setup could not start: "+proc->errorString();
            setupProcess=nullptr;proc->deleteLater();
        }
    });
    QObject::connect(proc,&QProcess::finished,proc,[proc,path](int code,QProcess::ExitStatus exit){
        const QString output=QString::fromLocal8Bit(proc->readAll()).trimmed();
        if(exit==QProcess::NormalExit && code==0 && RegisterLink(path))
            setupStatus="Chiaki Rig Motion (PS5) registered - UDP 30789 (restart SimHub if not listed)";
        else setupStatus="SimHub setup failed: "+(output.isEmpty()?QString("exit %1").arg(code):output.left(1200));
        qInfo().noquote()<<setupStatus;
        setupProcess=nullptr;proc->deleteLater();
    });
    QTimer::singleShot(45000,proc,[proc]{if(proc->state()!=QProcess::NotRunning)proc->kill();});
    proc->start();
#endif
}
bool RigMotion::Enabled(){QSettings s("Chiaki","ChiakiRig");return s.value(key("enabled"),false).toBool();}
RigMotion::RigMotion():config(loadConfig()){
    QSettings s("Chiaki","ChiakiRig");
    enabled=s.value(key("enabled"),false).toBool();logging=s.value(key("log"),true).toBool();
    contract=ReadContract(ProfilePath());
    emitter=QRandomGenerator::global()->generate64();session=QRandomGenerator::global()->generate64();
    clock.start();elapsed.start();status=enabled?"Motion disarmed - F9 to arm":"Motion disabled";
}
RigMotion::~RigMotion(){Stop();}
QString RigMotion::Diagnostics() const {
    if(!enabled)return "Motion disabled in settings";
    if(!armed)return "Motion not armed: "+status;
    const QString source=!config.heaveEnabled?"MASTER OFF":!config.rumbleTrigger?"Rumble disabled":lastSource==2?"Classic rumble":lastSource==1?"PCM":"none";
    return QString("Heave source: %1 | level %2% | band %3% | trigger %4\nHeave sent: %5 m/s2 | peak %6 | haptic peak %7 | limit %8")
        .arg(source).arg(lastLevel*100,0,'f',2).arg(lastShare*100,0,'f',1)
        .arg(!config.rumbleTrigger?"disabled":lastTrigger?"ON":"off")
        .arg(lastMotion.heave,0,'f',3).arg(heavePeak,0,'f',3).arg(impactPeak,0,'f',3).arg(config.heaveLimit,0,'f',2);
}
QByteArray RigMotion::Packet(const RigMotionValues &v,bool running){
    QByteArray data;QDataStream d(&data,QIODevice::WriteOnly);
    d.setByteOrder(QDataStream::LittleEndian);d.setFloatingPointPrecision(QDataStream::DoublePrecision);
    d<<contract.game<<contract.signature<<contract.major<<contract.minor<<emitter<<quint8(0)<<++counter<<quint8(running)<<quint8(!running)<<session
     <<quint8(0)<<quint8(running)<<quint8(0)<<quint8(0)<<double(elapsed.elapsed()/1000.0)<<quint32(0);
    d.setFloatingPointPrecision(QDataStream::SinglePrecision);
    d<<float(v.pitch)<<float(v.roll)<<float(v.heave);
    return data;
}
void RigMotion::Send(const RigMotionValues &v,bool running){
    if(!contract.fields){status="Motion UDP: missing profile contract";return;}
    const auto data=Packet(v,running);
    if(data.size()!=67){status="Motion UDP: unexpected packet length";return;}
    if(socket.writeDatagram(data,QHostAddress::LocalHost,contract.port)!=data.size())status="Motion UDP send failed: "+socket.errorString();
    else if(running){wasSending=true;lastMotion=v;heavePeak=(std::max)(heavePeak,std::abs(v.heave));impactPeak=(std::max)(impactPeak,std::abs(v.impact));status=QString("Motion UDP transmitting to 127.0.0.1:%1 (receiver not confirmed)").arg(contract.port);}
}
bool RigMotion::Toggle(){
    if(armed){Stop();return false;}
    if(!enabled){status="Motion disabled in settings";return false;}
    contract=ReadContract(ProfilePath());
    if(!contract.fields || !RegisterLink(contract.path)){status="Chiaki Motion profile not ready: "+setupStatus;return false;}
    core.Reset();tick.invalidate();spectralTick.invalidate();lastBand={};elapsed.restart();session=QRandomGenerator::global()->generate64();
    lastMotion={};lastLevel=lastShare=heavePeak=impactPeak=0;lastSource=0;lastTrigger=false;
    armed=true;status=QString("Motion armed: localhost:%1 (%2 fields). Select Chiaki Rig Motion in SimHub.").arg(contract.port).arg(contract.fields);
    if(logging){
        const QString root=QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        QDir().mkpath(root);csv.setFileName(QDir(root).filePath("RigMotion_LastRun.csv"));
        if(csv.open(QIODevice::WriteOnly|QIODevice::Truncate))csv.write("seconds,steer_deg,gas,brake,pitch_deg,roll_deg,road_ms2,impact_ms2,heave_ms2,throttle_seconds,peak_hz,band_rms,band_share,total_rms,pcm_packets,rumble_events,classic_level,haptic_source,used_level\n");
    }
    Send({},true); // Same neutral active packet as the independent UDP test.
    if(!wasSending){const auto error=status;Stop();status=error;return false;}
    return true;
}
void RigMotion::Stop(){
    if(wasSending){for(int i=0;i<3;++i)Send({},false);}
    wasSending=false;armed=false;lastMotion={};lastTrigger=false;core.Reset();tick.invalidate();spectralTick.invalidate();lastBand={};
    if(csv.isOpen()){csv.flush();csv.close();}
    status=enabled?"Motion disarmed - F9 to arm":"Motion disabled";
}
QString RigMotion::Tick(bool active,double steer,double gas,double brake,RigHapticSignal &signal){
    if(!active){if(armed||wasSending){Stop();status="Motion disarmed: focus or connection lost. Press F9 to re-arm.";}return status;}
    if(!armed)return status;
    // Target 62.5 Hz with the existing 8 ms rig timer; spectrum remains 25 Hz.
    if(tick.isValid() && tick.elapsed()<16)return status;
    double dt=tick.isValid()?tick.elapsed()/1000.0:0.016;
    if(dt>0.25){Stop();status="Motion disarmed: update stalled";return status;}
    tick.restart();
    if(!spectralTick.isValid() || spectralTick.elapsed()>=40){
        lastBand=signal.AnalyzeBand(config.lowHz,config.highHz);spectralTick.restart();
    }
    const auto band=lastBand;
    const auto raw=signal.Snapshot();
    double level=config.allFrequencies?raw.pcmRms:band.rms;
    double share=config.allFrequencies?1.0:band.fraction;
    bool fresh=config.allFrequencies?raw.pcmFresh:band.fresh;
    // Classical rumble has amplitude only, not a frequency spectrum.
    const bool useClassic=config.classicRumble && raw.rumbleFresh && raw.rumbleLevel>0 &&
        (!fresh || level<config.threshold || share*100<config.bandShare);
    if(useClassic){level=raw.rumbleLevel;share=1;fresh=true;}
    lastSource=useClassic?2:(fresh?1:0);lastLevel=level;lastShare=share;
    lastTrigger=config.heaveEnabled && config.rumbleTrigger && fresh && level>=config.threshold && share*100>=config.bandShare;
    auto v=core.Step(config,steer,gas,brake,fresh,level,share,dt);
    // Final wire-level guard: no vertical motion escapes the disabled master.
    if(!config.heaveEnabled){v.heave=v.road=v.impact=0;}
    else if(!config.rumbleTrigger){v.impact=0;v.heave=config.randomRoad?std::clamp(v.road,-config.heaveLimit,config.heaveLimit):0;}
    Send(v,true);
    if(csv.isOpen()) {
        const double values[]={elapsed.elapsed()/1000.0,steer,gas,brake,v.pitch,v.roll,v.road,v.impact,v.heave,v.drive,band.peakHz,band.rms,band.fraction,band.totalRms,double(raw.pcmPackets),double(raw.rumbleEvents),raw.rumbleLevel,useClassic?2.0:(fresh?1.0:0.0),level};
        QByteArray line;for(double n:values){if(!line.isEmpty())line+=',';line+=QByteArray::number(n,'f',5);}line+='\n';csv.write(line);
    }
    return status;
}
bool RigMotion::SelfTest(){
    if(!RigMotionCore::SelfTest())return false;
    RigMotion m;m.contract={1,2,1,0,profilePort,3,{}};
    RigMotionValues v;v.pitch=2;v.roll=-3;v.heave=0.5;
    auto b=m.Packet(v,true);
    if(b.size()!=67 || b[0]!=1 || b[4]!=2 || b[29]!=1 || b[30]!=0 || b[40]!=1)return false;
    QDataStream d(b.mid(55));d.setByteOrder(QDataStream::LittleEndian);d.setFloatingPointPrecision(QDataStream::SinglePrecision);
    float pitch=0,roll=0,heave=0;d>>pitch>>roll>>heave;
    if(pitch!=2 || roll!=-3 || heave!=0.5f)return false;
    auto stopped=m.Packet({},false);
    if(stopped.size()!=67 || stopped[29]!=0 || stopped[30]!=1 || stopped[40]!=0)return false;
    QUdpSocket receiver;
    if(!receiver.bind(QHostAddress::LocalHost,quint16(0)))return false;
    m.contract.port=receiver.localPort();m.Send(v,true);
    if(!receiver.hasPendingDatagrams() && !receiver.waitForReadyRead(2000))return false;
    QByteArray datagram;datagram.resize(int(receiver.pendingDatagramSize()));
    if(receiver.readDatagram(datagram.data(),datagram.size())!=67)return false;
    return datagram.size()==67 && datagram[29]==1;
}
void RigMotion::Configure(QWidget *parent){
    QDialog dlg(parent);dlg.setWindowTitle("Rig Motion - SimHub");dlg.resize(720,780);
    QSettings s("Chiaki","ChiakiRig");auto c=loadConfig();
    auto *outer=new QVBoxLayout(&dlg);
    auto *intro=new QLabel("Synthetic axis motion and real PS5 haptic frequency triggers. SimHub remains responsible for actuator limits and emergency stop. Test with actuators disabled first. F9 arms/disarms each stream; losing focus or input disconnect disarms. No measured vehicle speed.");
    intro->setWordWrap(true);outer->addWidget(intro);
    auto *enable=new QCheckBox("Allow motion (F9 to arm in stream)");enable->setChecked(s.value(key("enabled"),false).toBool());outer->addWidget(enable);
    RegisterProfile();
    auto *row=new QHBoxLayout;outer->addLayout(row);
    auto *retry=new QPushButton("Register / repair Chiaki profile");row->addWidget(retry);
    auto *folder=new QPushButton("Open profile folder");row->addWidget(folder);
    QObject::connect(retry,&QPushButton::clicked,&dlg,[]{RegisterProfile();});
    QObject::connect(folder,&QPushButton::clicked,&dlg,[]{
        const QString path=ProfilePath();if(!path.isEmpty())QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
    });
    auto *info=new QLabel;info->setWordWrap(true);outer->addWidget(info);
    auto update=[&]{
        info->setText(setupStatus+"\nIn SimHub select Chiaki Rig Motion (PS5). Restart SimHub once if needed. Local UDP 30789. F9 or Start Motion in the stream menu arms transmission. Unassigned axes stay neutral; configured axes must first reach neutral. Clicking another app disarms motion. Use the neutral UDP test below to diagnose reception independently.");
        retry->setEnabled(!setupProcess);
    };
    QTimer setupPoll;QObject::connect(&setupPoll,&QTimer::timeout,&dlg,update);setupPoll.start(500);update();
    // Explicit, bounded transport test, separate from the live motion session.
    // It sends only zero motion, never reads axes or the haptic signal, and
    // remains active while the user switches focus to the SimHub receiver.
    RigMotion probe;
    QTimer probeTimer;
    probeTimer.setTimerType(Qt::PreciseTimer);
    probeTimer.setInterval(16);
    QElapsedTimer probeTime;
    auto *probeButton=new QPushButton("Test neutral UDP (30 seconds)");
    auto *probeStatus=new QLabel("No test running. Disable actuators before testing.");
    auto *heaveTest=new QPushButton("Test direct heave (6 seconds, 1 Hz)");
    auto *rumbleTest=new QPushButton("Test rumble processing (6 seconds)");
    int probeMode=0;double testAmplitude=0;
    RigHapticSignal testSignal;
    probeStatus->setWordWrap(true);
    outer->addWidget(probeButton);
    auto *testRow=new QHBoxLayout;testRow->addWidget(heaveTest);testRow->addWidget(rumbleTest);outer->addLayout(testRow);
    outer->addWidget(probeStatus);
    auto stopProbe=[&]{
        probeTimer.stop();probe.Stop();
        probeButton->setText("Test neutral UDP (30 seconds)");
        heaveTest->setText("Test direct heave (6 seconds, 1 Hz)");
        rumbleTest->setText("Test rumble processing (6 seconds)");
        testSignal.Clear();probeMode=0;
    };
    QObject::connect(&probeTimer,&QTimer::timeout,&dlg,[&]{
        const int duration=probeMode==0?30000:6000;
        if(probeTime.elapsed()>=duration){
            const auto sent=probe.counter;const double peak=probe.heavePeak;
            stopProbe();
            probeStatus->setText(QString("Test finished (%1 packet attempts, peak heave %2 m/s2). Check SimHub receiver; local sends do not confirm reception.").arg(sent).arg(peak,0,'f',3));
            return;
        }
        const double seconds=probeTime.elapsed()/1000.0;
        if(probeMode==1){
            const double envelope=std::clamp((std::min)(seconds,6.0-seconds),0.0,1.0);
            RigMotionValues value;value.heave=testAmplitude*envelope*std::sin(2*3.141592653589793*seconds);
            probe.Send(value,true);
        } else if(probeMode==2){
            const bool on=std::fmod(seconds,2.0)<0.6 && seconds<5;
            testSignal.PushRumble(on?128:0,on?128:0);
            probe.Tick(true,0,0,0,testSignal);
        } else probe.Send({},true);
        probeStatus->setText(QString("%1 | packets: %2 | %3 s left | heave %4 m/s2 | peak %5")
            .arg(probe.status).arg(probe.counter).arg((duration-probeTime.elapsed()+999)/1000)
            .arg(probe.lastMotion.heave,0,'f',3).arg(probe.heavePeak,0,'f',3));
    });
    QObject::connect(probeButton,&QPushButton::clicked,&dlg,[&]{
        if(probeTimer.isActive()){stopProbe();probeStatus->setText("Neutral UDP test stopped.");return;}
        if(QMessageBox::question(&dlg,"Neutral UDP test","Turn OFF the physical motion actuators first. Stop any other Chiaki motion sender. The test sends zero motion as an active session for 30 seconds; you can switch to SimHub. Continue?")!=QMessageBox::Yes)return;
        probe.contract=ReadContract(ProfilePath());
        if(!probe.contract.fields || !RegisterLink(probe.contract.path)){
            probeStatus->setText("Profile not ready: "+setupStatus);return;
        }
        probeMode=0;probe.heavePeak=probe.impactPeak=0;
        probe.session=QRandomGenerator::global()->generate64();
        probe.elapsed.restart();probeTime.start();
        probeButton->setText("Stop neutral UDP test");
        probe.Send({},true);probeTimer.start();
    });
    auto *scroll=new QScrollArea;scroll->setWidgetResizable(true);outer->addWidget(scroll,1);
    auto *body=new QWidget;scroll->setWidget(body);auto *form=new QFormLayout(body);
    auto *heaveMaster=new QCheckBox("Enable ALL vertical motion / Heave (off = exactly zero)");heaveMaster->setChecked(c.heaveEnabled);form->addRow(heaveMaster);
    auto *road=new QCheckBox("Enable synthetic random road heave (independent of PS5)");road->setChecked(c.randomRoad);form->addRow(road);
    auto *rumble=new QCheckBox("Enable PS5 haptic / rumble heave");rumble->setChecked(c.rumbleTrigger);form->addRow(rumble);
    auto *wash=new QCheckBox("Pedals return to center while held (washout)");wash->setChecked(c.pedalWashout);form->addRow(wash);
    auto *continuous=new QCheckBox("Continuous haptic heave (otherwise isolated impacts)");continuous->setChecked(c.continuousRumble);form->addRow(continuous);
    auto *all=new QCheckBox("All haptic frequencies (diagnostic / amplitude mode)");all->setChecked(c.allFrequencies);form->addRow(all);
    auto *fallback=new QCheckBox("Also use classic PS5 rumble events (amplitude only)");fallback->setChecked(c.classicRumble);form->addRow(fallback);
    auto *hint=new QLabel("F10 / Rig Live shows received and sent data. Start with all frequencies enabled to rule out filtering. Direct heave bypasses PS5 and filters; rumble test exercises the current rumble settings with synthetic events. Tests are limited to 0.3 m/s2 or your lower configured limit.");hint->setWordWrap(true);form->addRow(hint);
    auto *quickRumble=new QPushButton("Enable unfiltered PS5 rumble (keep safety limits)");form->addRow(quickRumble);
    auto *onlyAxes=new QPushButton("Disable ALL Heave - keep steering and pedals");form->addRow(onlyAxes);
    QObject::connect(onlyAxes,&QPushButton::clicked,&dlg,[&]{heaveMaster->setChecked(false);road->setChecked(false);rumble->setChecked(false);});
    QObject::connect(quickRumble,&QPushButton::clicked,&dlg,[&]{heaveMaster->setChecked(true);rumble->setChecked(true);all->setChecked(true);fallback->setChecked(true);continuous->setChecked(true);road->setChecked(false);});
    auto startHeaveTest=[&](int mode){
        if(probeTimer.isActive()){stopProbe();probeStatus->setText("Test stopped.");return;}
        if(mode==2 && (!rumble->isChecked() || !fallback->isChecked())){
            probeStatus->setText("Enable PS5 haptic / rumble heave and classic rumble for the processing test.");return;
        }
        if(QMessageBox::question(&dlg,"Motion test","Disable physical actuators first and inspect the SimHub output. Only repeat with actuators enabled at safe low limits and with emergency stop available. Stop other motion senders. Continue?")!=QMessageBox::Yes)return;
        probe.contract=ReadContract(ProfilePath());
        if(!probe.contract.fields || !RegisterLink(probe.contract.path)){probeStatus->setText("Profile not ready: "+setupStatus);return;}
        testAmplitude=(std::min)(0.3,c.heaveLimit);
        if(testAmplitude<=0){probeStatus->setText("Combined heave hard limit is zero.");return;}
        probeMode=mode;probe.config=c;probe.config.randomRoad=false;probe.config.heaveEnabled=true; // explicit test bypasses master
        probe.config.rumbleTrigger=rumble->isChecked();probe.config.classicRumble=fallback->isChecked();
        probe.config.continuousRumble=continuous->isChecked();probe.config.allFrequencies=all->isChecked();
        probe.config.heaveLimit=testAmplitude;probe.config.impactMax=(std::min)(c.impactMax,testAmplitude);
        probe.core.Reset();probe.tick.invalidate();probe.spectralTick.invalidate();probe.lastBand={};
        probe.lastMotion={};probe.heavePeak=probe.impactPeak=0;probe.armed=mode==2;
        testSignal.Clear();
        probe.session=QRandomGenerator::global()->generate64();probe.elapsed.restart();probeTime.start();
        probe.Send({},true);
        (mode==1?heaveTest:rumbleTest)->setText("Stop test");
        probeTimer.start();
    };
    QObject::connect(heaveTest,&QPushButton::clicked,&dlg,[&]{startHeaveTest(1);});
    QObject::connect(rumbleTest,&QPushButton::clicked,&dlg,[&]{startHeaveTest(2);});
    for(const auto &item:settings){
        auto *spin=new QDoubleSpinBox;const bool percent=item.member==&RigMotionConfig::threshold;const double factor=percent?100:1;
        spin->setDecimals(2);spin->setRange(item.lo*factor,item.hi*factor);spin->setSingleStep(item.step*factor);spin->setValue(c.*item.member*factor);
        form->addRow(QString::fromLatin1(item.label),spin);
        auto member=item.member;QObject::connect(spin,&QDoubleSpinBox::valueChanged,&dlg,[&,member,factor](double v){c.*member=v/factor;});
    }
    auto *log=new QCheckBox("Record live haptic spectrum and motion CSV");log->setChecked(s.value(key("log"),true).toBool());outer->addWidget(log);
    auto *loc=new QLabel(QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("RigMotion_LastRun.csv"));loc->setTextInteractionFlags(Qt::TextSelectableByMouse);loc->setWordWrap(true);outer->addWidget(loc);
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel);outer->addWidget(buttons);
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dlg,[&]{
        if(enable->isChecked()&&!RegisterLink(ProfilePath())){QMessageBox::warning(&dlg,"SimHub","Chiaki profile is not ready. "+setupStatus);return;}
        if(c.highHz<c.lowHz){QMessageBox::warning(&dlg,"Frequency band","Upper frequency must be at least the lower frequency.");return;}
        dlg.accept();
    });
    const int result=dlg.exec();
    stopProbe();
    if(result==QDialog::Accepted){
        s.setValue(key("enabled"),enable->isChecked());
        s.remove(key("profile"));
        s.setValue(key("heaveEnabled"),heaveMaster->isChecked());
        s.setValue(key("road"),road->isChecked());s.setValue(key("rumble"),rumble->isChecked());s.setValue(key("log"),log->isChecked());
        s.setValue(key("pedalWashout"),wash->isChecked());s.setValue(key("continuousRumble"),continuous->isChecked());
        s.setValue(key("allFrequencies"),all->isChecked());s.setValue(key("classicRumble"),fallback->isChecked());
        for(const auto &item:settings)s.setValue(key(item.key),c.*item.member);
        s.sync();
    }
}
