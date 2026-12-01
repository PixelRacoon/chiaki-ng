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
namespace {
struct Setting {const char *key,*label;double RigMotionConfig::*member,lo,hi,step;};
const Setting settings[]={
    {"gasPitch","Gas pitch (deg)",&RigMotionConfig::gasPitch,-5,5,0.1},
    {"brakePitch","Brake pitch (deg)",&RigMotionConfig::brakePitch,-5,5,0.1},
    {"steerRoll","Steering roll (deg)",&RigMotionConfig::steerRoll,-5,5,0.1},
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
    {"heaveSmooth","Heave smoothing (ms)",&RigMotionConfig::heaveSmooth,20,1000,10},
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
    c.rumbleTrigger=s.value(key("rumble"),false).toBool();
    if(c.highHz<c.lowHz)c.highHz=c.lowHz;
    return c;
}
const QStringList fields={"YawDegrees","PitchDegrees","RollDegrees","YawRateDegreesPerSecond","PitchRateDegreesPerSecond","RollRateDegreesPerSecond","LocalSurgeMs2","LocalSwayMs2","LocalHeaveMs2","LocalVelocityForwardMps","LocalVelocityLateralMps","LocalVelocityUpMps","SpeedKmh","EngineRpm","Gear"};
}
RigMotion::Contract RigMotion::ReadContract(const QString &path){
    QFile f(path);if(!f.open(QIODevice::ReadOnly)||f.size()>1024*1024)return {};
    auto bytes=f.readAll();if(bytes.startsWith("\xef\xbb\xbf"))bytes.remove(0,3);
    const auto doc=QJsonDocument::fromJson(bytes).object();
    const auto d=doc.value("TelemetryDefinition").toObject();const auto a=d.value("Fields").toArray();
    if((a.size()!=13&&a.size()!=15)||d.value("ProtocolVersion").toInt()!=1)return {};
    for(int i=0;i<a.size();++i){auto o=a[i].toObject();if(o.value("FieldType").toString()!=fields[i]||o.value("TypeName").toString()!="StandardField")return {};}
    double game=doc.value("GameSignature").toDouble(),sig=doc.value("TelemetrySignature").toDouble();
    int port=doc.value("DefaultUDPPort").toInt(),maj=d.value("LayoutMajorVersion").toInt(),min=d.value("LayoutMinorVersion").toInt();
    if(game<=0||game>4294967295.0||sig<=0||sig>4294967295.0||port<1024||port>65535||maj!=1||min<0||min>65535)return {};
    return {quint32(game),quint32(sig),quint16(maj),quint16(min),quint16(port),int(a.size()),path};
}
QString RigMotion::Discover(){
    const QDir dir(QDir(qEnvironmentVariable("LOCALAPPDATA")).filePath("SimHub/ExternalSims/Registrations"));
    // Reuse only the known VisionMotion registration automatically. Explicit
    // file selection can reuse the GTA V bridge's matching 13-field contract.
    for(const auto &file:dir.entryList({"*.shlink","*.simlink"},QDir::Files)){
        QFile f(dir.filePath(file));if(!f.open(QIODevice::ReadOnly)||f.size()>65536)continue;
        QString path=QString::fromUtf8(f.readAll()).trimmed();
        if(path.startsWith(QChar(0xfeff)))path.remove(0,1);
        if(path.startsWith('"')&&path.endsWith('"'))path=path.mid(1,path.size()-2);
        if(!path.endsWith(".simdef",Qt::CaseInsensitive))continue;
        QFile def(path);if(!def.open(QIODevice::ReadOnly)||def.size()>1024*1024)continue;
        auto raw=def.readAll();if(raw.startsWith("\xef\xbb\xbf"))raw.remove(0,3);
        auto o=QJsonDocument::fromJson(raw).object();
        if(o.value("UniqueId").toString().compare("4ca253bd-e8d9-4dbb-a466-e1e11afc7b2e",Qt::CaseInsensitive)==0 && ReadContract(path).fields)return path;
    }
    return {};
}
RigMotion::RigMotion():config(loadConfig()){
    QSettings s("Chiaki","ChiakiRig");
    enabled=s.value(key("enabled"),false).toBool();logging=s.value(key("log"),true).toBool();
    QString path=s.value(key("profile")).toString();if(path.isEmpty())path=Discover();
    contract=ReadContract(path);
    emitter=QRandomGenerator::global()->generate64();session=QRandomGenerator::global()->generate64();
    clock.start();elapsed.start();status=enabled?"Motion disarmed - F9 to arm":"Motion disabled";
}
RigMotion::~RigMotion(){Stop();}
QByteArray RigMotion::Packet(const RigMotionValues &v,bool running){
    QByteArray data;QDataStream d(&data,QIODevice::WriteOnly);
    d.setByteOrder(QDataStream::LittleEndian);d.setFloatingPointPrecision(QDataStream::DoublePrecision);
    d<<contract.game<<contract.signature<<contract.major<<contract.minor<<emitter<<quint8(0)<<++counter<<quint8(running)<<quint8(!running)<<session
     <<quint8(0)<<quint8(running)<<quint8(0)<<quint8(0)<<double(clock.elapsed()/1000.0)<<quint32(0);
    d.setFloatingPointPrecision(QDataStream::SinglePrecision);
    const float vals[]={0,float(v.pitch),float(v.roll),0,0,0,0,0,float(v.heave),0,0,0,0};
    for(float x:vals)d<<x;
    if(contract.fields==15){d<<float(0);const char gear[8]={};d.writeRawData(gear,8);}
    return data;
}
void RigMotion::Send(const RigMotionValues &v,bool running){
    if(!contract.fields)return;
    const auto data=Packet(v,running);
    if(data.size()!=(contract.fields==15?119:107))return;
    if(socket.writeDatagram(data,QHostAddress::LocalHost,contract.port)!=data.size())status="Motion UDP send failed: "+socket.errorString();
    else if(running)wasSending=true;
}
bool RigMotion::Toggle(){
    if(armed){Stop();return false;}
    if(!enabled){status="Motion disabled in settings";return false;}
    if(!contract.fields){status="No valid signed SimHub definition; select it in Motion settings";return false;}
    core.Reset();tick.invalidate();elapsed.restart();session=QRandomGenerator::global()->generate64();counter=0;
    armed=true;status=QString("Motion armed: localhost:%1 (%2 fields)").arg(contract.port).arg(contract.fields);
    if(logging){
        const QString root=QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        QDir().mkpath(root);csv.setFileName(QDir(root).filePath("RigMotion_LastRun.csv"));
        if(csv.open(QIODevice::WriteOnly|QIODevice::Truncate))csv.write("seconds,steer,gas,brake,pitch_deg,roll_deg,road_ms2,impact_ms2,heave_ms2,throttle_seconds,peak_hz,band_rms,band_share,total_rms\n");
    }
    return true;
}
void RigMotion::Stop(){
    if(wasSending){for(int i=0;i<3;++i)Send({},false);}
    wasSending=false;armed=false;core.Reset();tick.invalidate();
    if(csv.isOpen()){csv.flush();csv.close();}
    status=enabled?"Motion disarmed - F9 to arm":"Motion disabled";
}
QString RigMotion::Tick(bool active,double steer,double gas,double brake,RigHapticSignal &signal){
    if(!active){if(armed||wasSending)Stop();return status;}
    if(!armed)return status;
    // 25 Hz transmission/spectral analysis. No buffered motion on UI stalls.
    if(tick.isValid() && tick.elapsed()<40)return status;
    double dt=tick.isValid()?tick.elapsed()/1000.0:0.04;
    if(dt>0.25){Stop();status="Motion disarmed: update stalled";return status;}
    tick.restart();
    auto band=signal.AnalyzeBand(config.lowHz,config.highHz);
    auto v=core.Step(config,steer,gas,brake,band.fresh,band.rms,band.fraction,dt);
    Send(v,true);
    if(csv.isOpen()) {
        const double values[]={elapsed.elapsed()/1000.0,steer,gas,brake,v.pitch,v.roll,v.road,v.impact,v.heave,v.drive,band.peakHz,band.rms,band.fraction,band.totalRms};
        QByteArray line;for(double n:values){if(!line.isEmpty())line+=',';line+=QByteArray::number(n,'f',5);}line+='\n';csv.write(line);
    }
    return status;
}
bool RigMotion::SelfTest(){
    if(!RigMotionCore::SelfTest())return false;
    RigMotion m;m.contract={1,2,1,1,30781,15,{}};
    RigMotionValues v;v.pitch=2;v.roll=-3;v.heave=0.5;
    auto b=m.Packet(v,true);
    if(b.size()!=119 || b[0]!=1 || b[4]!=2 || b[29]!=1)return false;
    // Header 55 bytes: fields yaw,pitch,roll,...,heave at index 8.
    QDataStream d(b.mid(55));d.setByteOrder(QDataStream::LittleEndian);d.setFloatingPointPrecision(QDataStream::SinglePrecision);
    float x=0;d>>x;if(x!=0)return false;d>>x;if(x!=2)return false;d>>x;if(x!=-3)return false;
    for(int i=3;i<=8;++i)d>>x;if(x!=0.5f)return false;
    m.contract.fields=13;return m.Packet({},false).size()==107;
}
void RigMotion::Configure(QWidget *parent){
    QDialog dlg(parent);dlg.setWindowTitle("Rig Motion - SimHub");dlg.resize(720,780);
    QSettings s("Chiaki","ChiakiRig");auto c=loadConfig();
    auto *outer=new QVBoxLayout(&dlg);
    auto *intro=new QLabel("Synthetic axis motion and real PS5 haptic frequency triggers. SimHub remains responsible for actuator limits and emergency stop. Test with actuators disabled first. F9 arms/disarms each stream; losing focus or input disconnect disarms. No measured vehicle speed.");
    intro->setWordWrap(true);outer->addWidget(intro);
    auto *enable=new QCheckBox("Allow motion (F9 to arm in stream)");enable->setChecked(s.value(key("enabled"),false).toBool());outer->addWidget(enable);
    auto *row=new QHBoxLayout;outer->addLayout(row);
    auto *path=new QLineEdit(s.value(key("profile"),Discover()).toString());row->addWidget(path,1);
    auto *browse=new QPushButton("Select signed .simdef");row->addWidget(browse);
    QObject::connect(browse,&QPushButton::clicked,&dlg,[&]{auto p=QFileDialog::getOpenFileName(&dlg,"Select existing SimHub definition",path->text(),"SimHub definition (*.simdef)");if(!p.isEmpty())path->setText(p);});
    auto *info=new QLabel;info->setWordWrap(true);outer->addWidget(info);
    auto update=[&]{auto p=ReadContract(path->text());info->setText(p.fields?QString("Valid saved definition: %1 fields | UDP 127.0.0.1:%2").arg(p.fields).arg(p.port):"No valid signed 13/15-field definition. Select the existing VisionMotion/GTA profile saved by SimHub.");};
    QObject::connect(path,&QLineEdit::textChanged,&dlg,update);update();
    auto *scroll=new QScrollArea;scroll->setWidgetResizable(true);outer->addWidget(scroll,1);
    auto *body=new QWidget;scroll->setWidget(body);auto *form=new QFormLayout(body);
    auto *road=new QCheckBox("Enable random road heave");road->setChecked(c.randomRoad);form->addRow(road);
    auto *rumble=new QCheckBox("Enable haptic band impact trigger");rumble->setChecked(c.rumbleTrigger);form->addRow(rumble);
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
        if(enable->isChecked()&&!ReadContract(path->text()).fields){QMessageBox::warning(&dlg,"SimHub","Select a valid signed definition first.");return;}
        if(c.highHz<c.lowHz){QMessageBox::warning(&dlg,"Frequency band","Upper frequency must be at least the lower frequency.");return;}
        dlg.accept();
    });
    if(dlg.exec()==QDialog::Accepted){
        s.setValue(key("enabled"),enable->isChecked());s.setValue(key("profile"),path->text());
        s.setValue(key("road"),road->isChecked());s.setValue(key("rumble"),rumble->isChecked());s.setValue(key("log"),log->isChecked());
        for(const auto &item:settings)s.setValue(key(item.key),c.*item.member);
        s.sync();
    }
}
