// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#include "riginput.h"
#if defined(Q_OS_WIN) && defined(CHIAKI_GUI_ENABLE_SDL_GAMECONTROLLER)
#include "controllermanager.h"
#include "rigmotion.h"
#include "rigshaker.h"
#include <QLibrary>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QStandardPaths>
#include <QDesktopServices>
#include <QUrl>
#include <QProcess>
#include <QHostAddress>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QDoubleSpinBox>
#include <QGroupBox>
#include <QProgressBar>
#include <QSlider>
#include <QPalette>
#include <QDebug>
#include <QWindow>
#include <functional>
#include <QHash>
#include <QPair>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <QSet>
#include <QStringList>
#include <algorithm>
#include <cmath>



struct ClassicSDL {
    QLibrary library;
    QString error;
    bool initialized=false;
    // Custom exports from the bundled, pinned Classic SDL2 build. Never use stock SDL haptics.
    using CreateSineFn=void *(*)(SDL_Joystick *,int,int *,int *);
    using PlaySineFn=int (*)(void *,int,int,int);
    using CloseSineFn=void (*)(void *);
    using SineStatusFn=int (*)(void *,unsigned *,unsigned *);
    CreateSineFn CreateSine=nullptr;
    PlaySineFn PlaySine=nullptr;
    CloseSineFn CloseSine=nullptr;
    SineStatusFn SineStatus=nullptr;
#define RIG_SDL_FUNCTION(name) decltype(&SDL_##name) name = nullptr
    RIG_SDL_FUNCTION(SetMainReady);
    RIG_SDL_FUNCTION(SetHint);
    RIG_SDL_FUNCTION(InitSubSystem);
    RIG_SDL_FUNCTION(QuitSubSystem);
    RIG_SDL_FUNCTION(PumpEvents);
    RIG_SDL_FUNCTION(JoystickUpdate);
    RIG_SDL_FUNCTION(NumJoysticks);
    RIG_SDL_FUNCTION(JoystickOpen);
    RIG_SDL_FUNCTION(JoystickClose);
    RIG_SDL_FUNCTION(JoystickGetAttached);
    RIG_SDL_FUNCTION(JoystickGetDeviceInstanceID);
    RIG_SDL_FUNCTION(JoystickGetDeviceGUID);
    RIG_SDL_FUNCTION(JoystickGetGUIDString);
    RIG_SDL_FUNCTION(JoystickNameForIndex);
    RIG_SDL_FUNCTION(JoystickGetDeviceType);
    RIG_SDL_FUNCTION(JoystickGetDeviceVendor);
    RIG_SDL_FUNCTION(IsGameController);
    RIG_SDL_FUNCTION(JoystickNumAxes);
    RIG_SDL_FUNCTION(JoystickNumButtons);
    RIG_SDL_FUNCTION(JoystickGetAxis);
    RIG_SDL_FUNCTION(JoystickGetButton);
    RIG_SDL_FUNCTION(GetError);
    RIG_SDL_FUNCTION(GetVersion);
    RIG_SDL_FUNCTION(JoystickAttachVirtual);
    RIG_SDL_FUNCTION(JoystickDetachVirtual);
    RIG_SDL_FUNCTION(JoystickSetVirtualAxis);
#undef RIG_SDL_FUNCTION
    ClassicSDL() : library(QDir(QCoreApplication::applicationDirPath()).filePath("SDL2-rig.dll")) {
        if(!library.load()) { error=library.errorString(); return; }
#define RESOLVE(name) name = reinterpret_cast<decltype(name)>(library.resolve("SDL_" #name)); if(!name){error="Missing SDL_" #name;return;}
        RESOLVE(SetMainReady); RESOLVE(SetHint); RESOLVE(InitSubSystem); RESOLVE(QuitSubSystem);
        RESOLVE(PumpEvents); RESOLVE(JoystickUpdate); RESOLVE(NumJoysticks); RESOLVE(JoystickOpen);
        RESOLVE(JoystickClose); RESOLVE(JoystickGetAttached); RESOLVE(JoystickGetDeviceInstanceID);
        RESOLVE(JoystickGetDeviceGUID); RESOLVE(JoystickGetGUIDString); RESOLVE(JoystickNameForIndex);
        RESOLVE(JoystickGetDeviceType); RESOLVE(JoystickGetDeviceVendor); RESOLVE(IsGameController); RESOLVE(JoystickNumAxes);
        RESOLVE(JoystickNumButtons); RESOLVE(JoystickGetAxis); RESOLVE(JoystickGetButton);
        RESOLVE(GetError); RESOLVE(GetVersion); RESOLVE(JoystickAttachVirtual);
        RESOLVE(JoystickDetachVirtual); RESOLVE(JoystickSetVirtualAxis);
#undef RESOLVE
        CreateSine=reinterpret_cast<CreateSineFn>(library.resolve("ChiakiRigSineCreate"));
        PlaySine=reinterpret_cast<PlaySineFn>(library.resolve("ChiakiRigSinePlay"));
        CloseSine=reinterpret_cast<CloseSineFn>(library.resolve("ChiakiRigSineClose"));
        SineStatus=reinterpret_cast<SineStatusFn>(library.resolve("ChiakiRigSineStatus"));
        SDL_version version{};
        GetVersion(&version);
        if(version.major!=2) {error="Expected native SDL2";return;}
        SetMainReady();
        SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");
        if(InitSubSystem(SDL_INIT_JOYSTICK|SDL_INIT_GAMECONTROLLER|SDL_INIT_EVENTS)<0) {
            error=QString::fromUtf8(GetError());return;
        }
        initialized=true;
    }
    void Sample() { if(initialized) {PumpEvents();JoystickUpdate();} }
    ~ClassicSDL() { if(initialized) QuitSubSystem(SDL_INIT_JOYSTICK|SDL_INIT_GAMECONTROLLER|SDL_INIT_EVENTS); }
};
struct NativeRigDevice {
    std::shared_ptr<ClassicSDL> api;
    SDL_Joystick *handle=nullptr;
    QString name,key;
    ~NativeRigDevice() {if(handle)api->JoystickClose(handle);}
};
struct NativeRigContext {
    std::shared_ptr<ClassicSDL> api=std::make_shared<ClassicSDL>();
    QMap<QString,std::shared_ptr<NativeRigDevice>> devices;
    void Refresh() {
        if(!api->initialized)return;
        api->Sample();
        QSet<QString> seen;
        for(int i=0;i<api->NumJoysticks();++i) {
            const char *n=api->JoystickNameForIndex(i);
            const QString name=QString::fromUtf8(n?n:"Unknown");
            const QString lower=name.toLower();
            if(api->JoystickGetDeviceVendor(i)==0x054c || lower.contains("dualsense")||lower.contains("dualshock")||lower.contains("wireless controller")||
                lower.contains("xbox")||lower.contains("xinput"))continue;
            if(api->IsGameController(i) && api->JoystickGetDeviceType(i)!=SDL_JOYSTICK_TYPE_WHEEL &&
               !lower.contains("rs50")&&!lower.contains("pedal")&&!lower.contains("moza")&&
               !lower.contains("shifter")&&!lower.contains("handbrake")&&!lower.contains("fanatec"))continue;
            const auto id=api->JoystickGetDeviceInstanceID(i);
            if(id<0)continue;
            char guid[33]{};
            api->JoystickGetGUIDString(api->JoystickGetDeviceGUID(i),guid,sizeof(guid));
            const QString key="CLASSIC:"+QString::fromLatin1(guid)+"|"+name;
            const QString slot=QString("CLASSIC:%1").arg(id);
            seen.insert(slot);
            if(devices.contains(slot))continue;
            auto d=std::make_shared<NativeRigDevice>();
            d->api=api;d->key=key;d->name=name;d->handle=api->JoystickOpen(i);
            if(d->handle)devices.insert(slot,d);
        }
        for(auto it=devices.begin();it!=devices.end();) {
            if(!seen.contains(it.key())||!api->JoystickGetAttached(it.value()->handle))it=devices.erase(it);
            else ++it;
        }
    }
};

struct RigDirectFeedback {
    std::shared_ptr<NativeRigDevice> device;
    void *effect=nullptr;
    QElapsedTimer burst,test;
    int duration=0,gain=-1,center=-1;
    QString status="Direct FFB disarmed - Shift+F10 to arm, Ctrl+F10 to test";
    bool fault=false,liveArmed=false;
    double liveLevel=0,livePeak=0,requestedPercent=0;
    quint64 bursts=0;
    QString driverState="No effect started";
    bool driverReportedPlaying=false;
    ~RigDirectFeedback(){Close();}
    void Close(){
        if(effect && device)device->api->CloseSine(effect);
        effect=nullptr;device.reset();burst.invalidate();duration=0;
    }
    void Stop(){Close();test.invalidate();liveArmed=false;}
    bool Fail(const QString &reason){
        Stop();fault=true;status=reason+" | stopped; re-open F8 to retry";return false;
    }
    void ReadStatus(){
        if(!effect || !device || !device->api->SineStatus)return;
        unsigned effectFlags=0,deviceFlags=0;
        const int valid=device->api->SineStatus(effect,&effectFlags,&deviceFlags);
        if(valid&1)driverReportedPlaying=driverReportedPlaying || (effectFlags&1);
        driverState=QString("Driver effect %1 | device flags %2 | ever playing %3")
            .arg((valid&1)?QString("0x%1").arg(effectFlags,0,16):QString("unavailable"))
            .arg((valid&2)?QString("0x%1").arg(deviceFlags,0,16):QString("unavailable"))
            .arg(driverReportedPlaying?"yes":"no");
    }
    bool Play(const std::shared_ptr<NativeRigDevice> &selected,int axis,double fraction,int hz){
        if(fault)return false;
        if(!selected || !selected->api->JoystickGetAttached(selected->handle))return Fail("Direct FFB: steering device unavailable");
        if(!selected->api->CreateSine || !selected->api->PlaySine || !selected->api->CloseSine)
            return Fail("Direct FFB: patched SDL2-rig.dll required");
        if(!effect || device!=selected){
            Close();device=selected;
            effect=device->api->CreateSine(device->handle,axis,&gain,&center);
            if(!effect)return Fail("Direct FFB open: "+QString::fromUtf8(device->api->GetError()));
        }
        // Never restart a partial sine wave. Each finite burst contains complete cycles.
        if(burst.isValid() && burst.elapsed()<duration+2)return true;
        const int magnitude=std::clamp(int(std::lround(fraction*10000)),0,500);
        const int periodUs=1000000/std::clamp(hz,5,80);
        const int cycles=hz<20?1:3;
        if(magnitude<=0)return true;
        if(device->api->PlaySine(effect,magnitude,periodUs,cycles)<0)
            return Fail("Direct FFB play: "+QString::fromUtf8(device->api->GetError()));
        duration=(periodUs*cycles+999)/1000;burst.restart();++bursts;ReadStatus();
        status=QString("Direct FFB %1% / %2 Hz | global gain %3 | center %4")
            .arg(magnitude/100.0,0,'f',2).arg(hz)
            .arg(gain<0?QString("unreadable"):QString::number(gain/100.0)+"%")
            .arg(center<0?QString("unreadable"):center?"on":"off");
        return true;
    }
};

bool RigInput::Device::Attached() const {
    return native ? native->api->JoystickGetAttached(native->handle) : handle && SDL_JoystickGetAttached(handle);
}
int RigInput::Device::Axes() const { return native?native->api->JoystickNumAxes(native->handle):SDL_JoystickNumAxes(handle); }
int RigInput::Device::Buttons() const { return native?native->api->JoystickNumButtons(native->handle):SDL_JoystickNumButtons(handle); }
int RigInput::Device::Axis(int i) const { return native?native->api->JoystickGetAxis(native->handle,i):SDL_JoystickGetAxis(handle,i); }
bool RigInput::Device::Button(int i) const {
    return native?native->api->JoystickGetButton(native->handle,i)!=0:SDL_JoystickGetButton(handle,i)!=0;
}
bool RigInput::SelfTest()
{
    ClassicSDL api;
    if(!api.initialized)return false;
    const int idx=api.JoystickAttachVirtual(SDL_JOYSTICK_TYPE_WHEEL,3,2,0);
    if(idx<0)return false;
    auto *joy=api.JoystickOpen(idx);
    bool ok=false;
    if(joy) {
        api.JoystickSetVirtualAxis(joy,0,16384);
        api.Sample();
        ok=api.JoystickGetAxis(joy,0)==16384;
        api.JoystickSetVirtualAxis(joy,0,-16384);
        api.Sample();
        ok=ok && api.JoystickGetAxis(joy,0)==-16384;
        api.JoystickClose(joy);
    }
    api.JoystickDetachVirtual(idx);
    Binding steering;steering.rest=0;steering.negative=-32768;steering.positive=32767;steering.captures=7;
    Binding pedal;pedal.rest=32767;pedal.positive=-32768;pedal.captures=5;
    ChiakiControllerState combined;chiaki_controller_state_set_idle(&combined);
    combined.left_x=30000;combined.r2_state=200;combined.l2_state=180;combined.right_x=3210;combined.buttons=CHIAKI_CONTROLLER_BUTTON_CROSS;
    MergeAxes(combined,-5000,50,30,CHIAKI_CONTROLLER_BUTTON_R1);
    if(combined.left_x!=-5000 || combined.r2_state!=50 || combined.l2_state!=30 || combined.right_x!=3210 || !(combined.buttons&CHIAKI_CONTROLLER_BUTTON_CROSS) || !(combined.buttons&CHIAKI_CONTROLLER_BUTTON_R1))return false;
    MergeAxes(combined,0,0,0,0);
    if(combined.left_x!=-5000 || combined.r2_state!=50)return false;
    return ok && RigShaker::SelfTest() && RigHapticSignal::SelfTest() && RigMotion::SelfTest() && AxisValue(steering,0,-32768)==-1 && AxisValue(steering,0,32767)==1 &&
        AxisValue(pedal,1,32767)==0 && AxisValue(pedal,1,-32768)==1 && [] {
            Binding b; b.deadzone=0; b.gamma=0.5;
            if(std::abs(CurveValue(b,0,0.25)-0.5)>1e-9 || std::abs(CurveValue(b,0,-0.25)+0.5)>1e-9) return false;
            b.gamma=2.0;
            if(std::abs(CurveValue(b,1,0.5)-0.25)>1e-9) return false;
            b.gamma=1.0;b.saturation=50;b.deadzone=5;b.minOutput=10;
            if(CurveValue(b,1,0.04)!=0 || CurveValue(b,1,0.5)!=1) return false;
            double previous=0;
            for(int i=0;i<=1000;++i) {const double v=CurveValue(b,1,i/1000.0);if(v<previous||v>1) return false;previous=v;}
            return true;
        }();
}

namespace {
constexpr const char *names[] = {"Steering (left stick X)", "Throttle (R2)", "Brake (L2)", "Handbrake (R1)",
    "Cross", "Circle", "Square", "Triangle", "D-pad left", "D-pad right", "D-pad up", "D-pad down",
    "L1", "R1", "L3", "R3", "Options", "Share", "Touchpad", "PS"};
constexpr uint32_t masks[] = {
    CHIAKI_CONTROLLER_BUTTON_CROSS, CHIAKI_CONTROLLER_BUTTON_MOON, CHIAKI_CONTROLLER_BUTTON_BOX,
    CHIAKI_CONTROLLER_BUTTON_PYRAMID, CHIAKI_CONTROLLER_BUTTON_DPAD_LEFT, CHIAKI_CONTROLLER_BUTTON_DPAD_RIGHT,
    CHIAKI_CONTROLLER_BUTTON_DPAD_UP, CHIAKI_CONTROLLER_BUTTON_DPAD_DOWN, CHIAKI_CONTROLLER_BUTTON_L1,
    CHIAKI_CONTROLLER_BUTTON_R1, CHIAKI_CONTROLLER_BUTTON_L3, CHIAKI_CONTROLLER_BUTTON_R3,
    CHIAKI_CONTROLLER_BUTTON_OPTIONS, CHIAKI_CONTROLLER_BUTTON_SHARE, CHIAKI_CONTROLLER_BUTTON_TOUCHPAD,
    CHIAKI_CONTROLLER_BUTTON_PS};
QString keyFor(int row, const QString &field) { return QString("RigInputV1/%1/%2").arg(row).arg(field); }
}
bool RigInput::Enabled()
{
    QSettings s("Chiaki", "ChiakiRig");
    return s.value("RigInputV1/enabled", false).toBool();
}
RigInput::Bindings RigInput::Load()
{
    QSettings s("Chiaki", "ChiakiRig");
    Bindings out{};
    for(int i = 0; i < BindingCount; ++i) {
        auto &b = out[i];
        b.device = s.value(keyFor(i,"device")).toString();
        b.channel = s.value(keyFor(i,"channel"),0).toInt();
        b.rest = s.value(keyFor(i,"rest"),0).toInt();
        b.negative = s.value(keyFor(i,"negative"),0).toInt();
        b.positive = s.value(keyFor(i,"positive"),0).toInt();
        b.captures = s.value(keyFor(i,"captures"),0).toInt();
        b.gamma = std::clamp(s.value(keyFor(i,"gamma"),1.0).toDouble(),0.25,3.0);
        b.deadzone = std::clamp(s.value(keyFor(i,"deadzone"),i==0?1.5:2.0).toDouble(),0.0,20.0);
        b.saturation = std::clamp(s.value(keyFor(i,"saturation"),100.0).toDouble(),30.0,100.0);
        b.minOutput = std::clamp(s.value(keyFor(i,"minOutput"),0.0).toDouble(),0.0,30.0);
        b.wheelRange = std::clamp(s.value(keyFor(i,"wheelRange"),900).toInt(),180,2160);
    }
    return out;
}
void RigInput::Save(const Bindings &values, bool enabled)
{
    QSettings s("Chiaki", "ChiakiRig");
    for(int i = 0; i < BindingCount; ++i) {
        const auto &b = values[i];
        s.setValue(keyFor(i,"device"),b.device);
        s.setValue(keyFor(i,"channel"),b.channel);
        s.setValue(keyFor(i,"rest"),b.rest);
        s.setValue(keyFor(i,"negative"),b.negative);
        s.setValue(keyFor(i,"positive"),b.positive);
        s.setValue(keyFor(i,"captures"),b.captures);
        s.setValue(keyFor(i,"gamma"),b.gamma);
        s.setValue(keyFor(i,"deadzone"),b.deadzone);
        s.setValue(keyFor(i,"saturation"),b.saturation);
        s.setValue(keyFor(i,"minOutput"),b.minOutput);
        s.setValue(keyFor(i,"wheelRange"),b.wheelRange);
    }
    s.setValue("RigInputV1/enabled",enabled);
    s.sync();
}
QString RigInput::DeviceKey(int index)
{
    char guid[33]{};
    SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(index),guid,sizeof(guid));
    const char *name = SDL_JoystickNameForIndex(index);
    return QString::fromLatin1(guid) + "|" + QString::fromUtf8(name ? name : "Unknown");
}
bool RigInput::Candidate(int index)
{
    const char *name = SDL_JoystickNameForIndex(index);
    const QString n = QString::fromUtf8(name ? name : "").toLower();
    if(SDL_JoystickGetDeviceVendor(index)==0x054c || n.contains("dualsense") || n.contains("dualshock") ||
       n.contains("wireless controller") || n.contains("xbox") || n.contains("xinput") ||
       n.contains("gamepad") || n.contains("game pad"))return false;
    const bool racing=n.contains("rs50") || n.contains("racing wheel") || n.contains("pedal") ||
           n.contains("shifter") || n.contains("handbrake") || n.contains("simagic") ||
           n.contains("moza") || n.contains("fanatec") || n.contains("thrustmaster wheel");
    return racing || SDL_JoystickGetDeviceType(index)==SDL_JOYSTICK_TYPE_WHEEL || !SDL_IsGameController(index);
}
bool RigInput::IsReservedDevice(int index)
{
    if(!Candidate(index) || !Enabled()) return false;
    const auto key = DeviceKey(index);
    const auto config = Load();
    return std::any_of(config.begin(),config.end(),[&](const Binding &b){
        return b.device == key || ((b.device.startsWith("DI:") || b.device.startsWith("CLASSIC:")) && b.device.section('|',1).compare(key.section('|',1),Qt::CaseInsensitive)==0);
    });
}
RigInput::RigInput(bool preview) : bindings(Load()), motion(std::make_unique<RigMotion>())
{
    if(preview || DirectFeedbackEnabled() || std::any_of(bindings.begin(),bindings.end(),[](const Binding &b){return b.device.startsWith("CLASSIC:");}))
        native=std::make_unique<NativeRigContext>();
    inputEnabled=Enabled();
    if(!preview && RigShaker::Enabled())shaker=std::make_unique<RigShaker>();
    directEnabled=!preview && DirectFeedbackEnabled();
    tfEnabled=!preview && !directEnabled && TrueforceBridgeEnabled();
    if(directEnabled){
        direct=std::make_unique<RigDirectFeedback>();
        QSettings s("Chiaki","ChiakiRig");
        const double savedLimit=s.value("RigDirectFeedbackV1/limit",1.0).toDouble();
        directLimit=std::isfinite(savedLimit)?std::clamp(savedLimit,0.0,5.0):1.0;
        directBoost=std::clamp(s.value("RigDirectFeedbackV1/boost",4).toInt(),1,20);
        directHz=std::clamp(s.value("RigDirectFeedbackV1/hz",50).toInt(),20,80);
        directDevice=s.value("RigDirectFeedbackV1/device").toString();
        directArmWithMotion=s.value("RigDirectFeedbackV1/armWithMotion",false).toBool();
        directAxis=std::clamp(s.value("RigDirectFeedbackV1/axis",0).toInt(),0,15);
    }
    Refresh(true);Sample();
}
RigInput::~RigInput()
{
    StopFeedback();
    StopShaker();
    motion.reset();
    for(const auto &d : devices) if(d.handle) SDL_JoystickClose(d.handle);
    devices.clear();
}
void RigInput::Refresh(bool force)
{
    if(!force && scan.isValid() && scan.elapsed() < 500) return;
    scan.restart();
    if(native)native->Refresh();
    for(auto it=devices.begin();it!=devices.end();) {
        if(it->native && (!native || !native->devices.contains(it.key()))) {
            for(int i=0;i<BindingCount;++i) if(bindings[i].device==it->key) armed[i]=false;
            it=devices.erase(it);
        } else ++it;
    }
    if(native)for(auto it=native->devices.cbegin();it!=native->devices.cend();++it) {
        if(!devices.contains(it.key())) devices.insert(it.key(),Device{it.value()->key,it.value()->name+" [Classic SDL2]",nullptr,it.value()});
    }
    if(!(SDL_WasInit(SDL_INIT_JOYSTICK) & SDL_INIT_JOYSTICK)) return;
    for(auto it = devices.begin(); it != devices.end();) {
        if(it->handle && !SDL_JoystickGetAttached(it->handle)) {
            const QString key = it->key;
            for(int i=0;i<BindingCount;++i) if(bindings[i].device==key) armed[i]=false;
            SDL_JoystickClose(it->handle);
            it = devices.erase(it);
        } else ++it;
    }
    for(int i=0;i<SDL_NumJoysticks();++i) {
        if(!Candidate(i)) continue;
        const auto id = SDL_JoystickGetDeviceInstanceID(i);
        const QString slot=QString("SDL:%1").arg(id);
        if(id < 0 || devices.contains(slot)) continue;
        auto *joy = SDL_JoystickOpen(i);
        if(!joy) continue;
        const char *n = SDL_JoystickName(joy);
        devices.insert(slot, Device{DeviceKey(i),QString::fromUtf8(n ? n : "Unknown")+" [SDL]",joy,{}});
    }
}
void RigInput::Sample()
{
    SDL_JoystickUpdate();
    if(native)native->api->Sample();
}
RigInput::Device *RigInput::Find(const QString &key)
{
    if(key.isEmpty()) return nullptr;
    Device *found = nullptr;
    for(auto &d : devices) {
        if(d.key != key || !d.Attached()) continue;
        if(found) return nullptr;
        found = &d;
    }
    return found;
}
RigInput::Device *RigInput::FindFeedbackWheel(){
    const QString key=directDevice.isEmpty()?bindings[0].device:directDevice;
    auto *d=Find(key);
    return d && d->native && FeedbackAxis()>=0 && FeedbackAxis()<d->Axes()?d:nullptr;
}
int RigInput::FeedbackAxis() const {return directDevice.isEmpty()?bindings[0].channel:directAxis;}
bool RigInput::FeedbackCentered(Device *d,int axis,int range){
    return d && d->native && axis>=0 && axis<d->Axes() && std::abs(double(d->Axis(axis))/32768.0*std::clamp(range,180,2160)/2.0)<=15;
}
bool RigInput::AxisValid(const Binding &b, int row)
{
    if(row == 0)
        return (b.captures & 7)==7 && (b.negative-b.rest)*(double)(b.positive-b.rest)<0 &&
               std::abs(b.negative-b.rest)>=512 && std::abs(b.positive-b.rest)>=512;
    return (b.captures & 5)==5 && std::abs(b.positive-b.rest)>=512;
}
double RigInput::RawAxisValue(const Binding &b,int row,int raw)
{
    if(!AxisValid(b,row)) return 0;
    if(row==0) {
        const bool right=(raw-b.rest)*double(b.positive-b.rest)>=0;
        const double magnitude=std::clamp((raw-b.rest)/double((right?b.positive:b.negative)-b.rest),0.0,1.0);
        return right?magnitude:-magnitude;
    }
    return std::clamp((raw-b.rest)/double(b.positive-b.rest),0.0,1.0);
}
double RigInput::CurveValue(const Binding &b,int row,double input)
{
    const double dead=std::clamp(b.deadzone<0?(row==0?1.5:2.0):b.deadzone,0.0,20.0)/100.0;
    const double sat=std::clamp(b.saturation,30.0,100.0)/100.0;
    const double x=std::abs(std::clamp(input,row==0?-1.0:0.0,1.0));
    if(x<=dead) return 0;
    if(x>=sat) return input<0?-1.0:1.0;
    const double u=std::clamp((x-dead)/(sat-dead),0.0,1.0);
    const double min=std::clamp(b.minOutput,0.0,30.0)/100.0;
    const double y=min+(1.0-min)*std::pow(u,std::clamp(b.gamma,0.25,3.0));
    return input<0?-y:y;
}
double RigInput::AxisValue(const Binding &b,int row,int raw)
{
    return CurveValue(b,row,RawAxisValue(b,row,raw));
}

namespace {
class CurveGraph : public QWidget {
public:
    bool steering;
    double input=0, output=0;
    bool connected=false;
    std::function<double(double)> curve;
    explicit CurveGraph(bool steer,QWidget *parent=nullptr):QWidget(parent),steering(steer) {
        setMinimumSize(420,230);
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto pal=palette();
        p.fillRect(rect(),pal.color(QPalette::Base));
        const QRectF r=QRectF(rect()).adjusted(49,20,-21,-44);
        const double lo=steering?-1.0:0.0;
        auto pt=[&](double x,double y){return QPointF(r.left()+(x-lo)/(1.0-lo)*r.width(),r.bottom()-(y-lo)/(1.0-lo)*r.height());};
        const auto fg=pal.color(QPalette::Text);
        for(int i=0;i<=4;++i) {
            double v=lo+(1.0-lo)*i/4.0;
            p.setPen(QPen(pal.color(QPalette::Mid),std::abs(v)<0.001?1.3:0.6));
            p.drawLine(pt(v,lo),pt(v,1));
            p.drawLine(pt(lo,v),pt(1,v));
            p.setPen(fg);
            p.drawText(QRectF(pt(v,lo).x()-23,r.bottom()+3,46,16),Qt::AlignCenter,QString::number(qRound(v*100)));
            p.drawText(QRectF(1,pt(lo,v).y()-8,43,16),Qt::AlignRight|Qt::AlignVCenter,QString::number(qRound(v*100)));
        }
        p.setPen(QPen(pal.color(QPalette::Mid),1,Qt::DashLine));
        p.drawLine(pt(lo,lo),pt(1,1));
        if(curve) {
            QPainterPath path;
            path.moveTo(pt(lo,curve(lo)));
            for(int i=1;i<=400;++i) {
                double x=lo+(1.0-lo)*i/400.0;
                path.lineTo(pt(x,curve(x)));
            }
            p.setPen(QPen(pal.color(QPalette::Highlight),2.5));
            p.drawPath(path);
        }
        if(connected) {
            const QPointF dot=pt(input,output);
            p.setPen(QPen(fg,1,Qt::DotLine));
            p.drawLine(pt(input,lo),dot);
            p.drawLine(pt(lo,output),dot);
            p.setBrush(pal.color(QPalette::Highlight));
            p.setPen(QPen(fg,1));
            p.drawEllipse(dot,5,5);
        }
        p.setPen(fg);
        p.drawText(QRectF(r.left(),r.bottom()+21,r.width(),20),Qt::AlignCenter,QStringLiteral("Physical input (%)"));
        p.drawText(QRectF(r.left(),0,r.width(),18),Qt::AlignLeft,QStringLiteral("PS5 controller output (%)"));
    }
};
}
bool RigInput::Poll(bool active)
{
    Refresh();
    Sample();
    int steer=0, gas=0, stop=0;
    uint32_t pressed=0;
    motionReadyMask=0;
    QStringList issues;
    motionSteer=motionGas=motionBrake=0;
    for(int i=0;i<BindingCount;++i) {
        const auto &b=bindings[i];
        auto *joy=active?Find(b.device):nullptr;
        if(!joy || b.channel<0) { if(i<3 && !b.device.isEmpty())issues<<QString::fromLatin1(names[i])+": offline/ambiguous";armed[i]=false; continue; }
        if(i<AxisCount) {
            if(b.channel>=joy->Axes() || !AxisValid(b,i)) {if(i<3)issues<<QString::fromLatin1(names[i])+": invalid assignment";armed[i]=false;continue;}
            const auto v=AxisValue(b,i,joy->Axis(b.channel));
            if(!armed[i]) {
                if(std::abs(RawAxisValue(b,i,joy->Axis(b.channel)))<=0.05 && std::abs(v)<=0.05) armed[i]=true;
                else {if(i<3)issues<<QString::fromLatin1(names[i])+": release/center first";continue;}
            }
            if(i<3)motionReadyMask|=1u<<i;
            const double physical=RawAxisValue(b,i,joy->Axis(b.channel));
            if(i==0)motionSteer=physical*b.wheelRange/2.0;
            if(i==1)motionGas=physical;
            if(i==2)motionBrake=physical;
            if(i==0) steer=static_cast<int>(std::lround(v*32767));
            if(i==1) gas=static_cast<int>(std::lround(v*255));
            if(i==2) stop=static_cast<int>(std::lround(v*255));
            if(i==3 && v>=0.5) pressed |= CHIAKI_CONTROLLER_BUTTON_R1;
        } else {
            if(b.channel>=joy->Buttons()) {armed[i]=false;continue;}
            const bool down=joy->Button(b.channel)!=0;
            if(!armed[i]) {if(!down) armed[i]=true; else continue;}
            if(down) pressed|=masks[i-AxisCount];
        }
    }
    inputStatus=!active?"Rig input paused":issues.isEmpty()?QString("Motion axes ready: %1/3").arg(int(bool(motionReadyMask&1))+int(bool(motionReadyMask&2))+int(bool(motionReadyMask&4))):issues.join(" | ");
    const bool changed=steering!=steer || throttle!=gas || brake!=stop || buttons!=pressed;
    steering=steer; throttle=gas; brake=stop; buttons=pressed;
    return changed;
}
void RigInput::MergeAxes(ChiakiControllerState &state,int steering,int throttle,int brake,uint32_t buttons)
{
    // An actively used rig axis wins even over a stronger pad axis. When
    // released, the pad retains its native control (including walking).
    if(steering!=0)state.left_x=static_cast<int16_t>(steering);
    if(throttle!=0)state.r2_state=static_cast<uint8_t>(throttle);
    if(brake!=0)state.l2_state=static_cast<uint8_t>(brake);
    state.buttons|=buttons;
}
void RigInput::Merge(ChiakiControllerState &state) const
{
    if(inputEnabled)MergeAxes(state,steering,throttle,brake,buttons);
}
QString RigInput::InputStatus() const {return inputStatus;}
// Independent FFB modes: the native sine extension never opens SDL Haptic or resets global force settings.
bool RigInput::DirectFeedbackEnabled(){QSettings s("Chiaki","ChiakiRig");return s.value("RigDirectFeedbackV1/enabled",false).toBool();}
// TRUEFORCE integration through a separate audio-source process and TF4ALL.
bool RigInput::TrueforceBridgeEnabled(){
    QSettings s("Chiaki","ChiakiRig");
    return s.value("RigTrueforceBridgeV1/enabled",false).toBool();
}
QString RigInput::MotionDiagnostics() const {return motion?motion->Diagnostics():QString("Motion unavailable");}
QString RigInput::ShakerDiagnostics() const {return shaker?shaker->Diagnostics():QString("Bass shaker disabled");}
void RigInput::StopShaker(){shaker.reset();}
bool RigInput::ShakerEnabled(){return RigShaker::Enabled();}
QString RigInput::FeedbackDiagnostics() const {
    if(direct){
        auto *wheel=const_cast<RigInput *>(this)->FindFeedbackWheel();
        const bool exports=wheel && wheel->native && wheel->native->api->CreateSine && wheel->native->api->PlaySine && wheel->native->api->CloseSine;
        direct->ReadStatus();
        return direct->status+QString("\nFFB output: %1 | DLL extension: %2 | armed %3 | bursts %4\n%5\nFFB input %6% | peak %7% | requested %8%") .arg(wheel?wheel->name:QString("not configured / unavailable")).arg(exports?"yes":"no").arg(direct->liveArmed?"yes":"no").arg(direct->bursts).arg(direct->driverState).arg(direct->liveLevel*100,0,'f',2).arg(direct->livePeak*100,0,'f',2).arg(direct->requestedPercent,0,'f',2);
    }
    if(!tfEnabled)return "TRUEFORCE bridge disabled";
    return QString("TRUEFORCE UDP: %1 live packets | %2 test packets | helper: %3 | audio queued total %4 KB%5")
        .arg(tfPackets).arg(tfTestPackets).arg(tfAck.isValid() && tfAck.elapsed()<1000?(tfAudioOpen?"receiving / audio open":"receiving / audio stopped"):"no recent reply").arg(tfAudioBytes/1024)
        .arg(tfTest.isValid()?" | TEST ACTIVE":"");
}
QString RigInput::ToggleDirectFeedback(){
    if(!direct)return "Enable DirectInput balanced sine in F8 first";
    if(direct->fault)return direct->status;
    if(direct->liveArmed || direct->test.isValid()){direct->Stop();direct->status="Direct FFB disarmed";return direct->status;}
    auto *wheel=FindFeedbackWheel();
    if(!wheel || !AxisValid(bindings[0],0) || !(motionReadyMask&1) || std::abs(motionSteer)>15 || !FeedbackCentered(wheel,FeedbackAxis(),bindings[0].wheelRange))
        return direct->status="Direct FFB: select independent Classic SDL2 output in F8 and center both steering readings";
    if(directLimit<=0)return "Set a nonzero Direct FFB limit first";
    direct->liveArmed=true;direct->livePeak=0;direct->status="Direct FFB armed - waiting for PS5 haptics";return direct->status;
}
QString RigInput::ToggleFeedbackTest(){
    if(direct){
        if(direct->fault)return direct->status;
        if(direct->test.isValid()){direct->Stop();direct->status="Direct FFB test stopped";return direct->status;}
        if(directLimit<=0)return "Set a nonzero Direct FFB limit first";
        direct->Stop();direct->test.start();direct->status="Direct FFB: 1 second, 5 Hz, max 0.5% test";return direct->status;
    }
    if(!tfEnabled)return "Enable TRUEFORCE audio bridge first";
    if(tfTest.isValid()){StopFeedback();return "TRUEFORCE test stopped";}
    StopFeedback();tfTestSamples=0;tfTestPackets=0;tfTest.start();
    return "TRUEFORCE: 2-second synthetic 80 Hz test (not PS5 data)";
}
void RigInput::StopFeedback(){
    if(direct){const bool wasActive=direct->liveArmed || direct->test.isValid();direct->Stop();direct->liveLevel=direct->requestedPercent=0;if(!direct->fault && wasActive)direct->status="Direct FFB disarmed on pause/focus loss - Shift+F10 to arm";}
    if(tfSending)tfSocket.writeDatagram(QByteArray("CTF1",4),QHostAddress::LocalHost,30790);
    tfSending=false;tfLast.invalidate();tfTest.invalidate();
}
QString RigInput::UpdateFeedback(RigHapticSignal &signal,bool active)
{
    // Drain even when inactive so a later start never replays old samples.
    auto pcm=signal.TakePcm();
    // Fan out the same PCM batch before any wheel-specific early return.
    if(shaker)shaker->Update(pcm,signal.Snapshot(),active);
    if(direct){
        if(!active){StopFeedback();return direct->status;}
        if(direct->fault)return direct->status;
        const auto raw=signal.Snapshot();
        const double level=(std::max)(raw.pcmFresh?raw.pcmRms:0.0,raw.rumbleFresh?raw.rumbleLevel:0.0);
        direct->liveLevel=level;direct->livePeak=(std::max)(direct->livePeak,level);
        if(!direct->liveArmed && !direct->test.isValid()){direct->requestedPercent=0;return direct->status;}
        auto *wheel=FindFeedbackWheel();
        if(!wheel || !AxisValid(bindings[0],0) || !(motionReadyMask&1)){
            direct->Stop();direct->status="Direct FFB: selected output or calibrated steering unavailable";return direct->status;
        }
        // Stop on any large steering deflection during the deliberately low-frequency test.
        if(direct->test.isValid()){
            if(direct->test.elapsed()>=1000 || std::abs(motionSteer)>15 || !FeedbackCentered(wheel,FeedbackAxis(),bindings[0].wheelRange)){
                direct->Stop();direct->status="Direct FFB test finished / stopped - Shift+F10 to arm";return direct->status;
            }
            direct->Play(wheel->native,FeedbackAxis(),(std::min)(0.005,directLimit/100.0),5);
            return direct->status;
        }
        const double fraction=level>=0.001?std::clamp(level*directBoost,0.0,1.0)*directLimit/100.0:0;
        direct->requestedPercent=fraction*100;
        if(fraction<0.0001){
            // Allow an in-progress finite cycle burst to complete instead of repeatedly chopping half waves.
            if(!direct->burst.isValid() || direct->burst.elapsed()>=direct->duration){
                direct->status="Direct FFB armed - waiting for PS5 haptics";
            }
        } else direct->Play(wheel->native,FeedbackAxis(),fraction,directHz);
        return direct->status;
    }
    if(!tfEnabled || !active){
        StopFeedback();
        return tfEnabled?"TRUEFORCE bridge paused":"TRUEFORCE bridge disabled";
    }
    while(tfSocket.hasPendingDatagrams()){
        char ack[16];QHostAddress from;quint16 port=0;
        const auto n=tfSocket.readDatagram(ack,sizeof(ack),&from,&port);
        if((n==5 || n==13) && from==QHostAddress::LocalHost && port==30790 && QByteArray(ack,4)=="CTA1"){
            tfAudioOpen=ack[4]==1;tfAck.restart();
            if(n==13){tfAudioBytes=0;for(int i=0;i<8;++i)tfAudioBytes|=quint64(quint8(ack[5+i]))<<(8*i);}
        }
    }
    if(tfTest.isValid()){
        if(tfTest.elapsed()>=2000){StopFeedback();return "TRUEFORCE stream test finished";}
        const int target=int(tfTest.elapsed()*3);
        const int count=std::clamp(target-tfTestSamples,0,120);
        if(count>0){
            QByteArray packet("CTF2",4);
            for(int i=0;i<count;++i){
                const int16_t v=int16_t(std::lround(12000*std::sin(2*3.141592653589793*80*(target-count+i)/3000.0)));
                for(int ch=0;ch<2;++ch){packet.append(char(quint16(v)&255));packet.append(char(quint16(v)>>8));}
            }
            tfTestSamples=target;
            if(tfSocket.writeDatagram(packet,QHostAddress::LocalHost,30790)!=packet.size()){StopFeedback();return "TRUEFORCE test UDP error";}
            tfSending=true;tfLast.restart();++tfTestPackets;
        }
        return "TRUEFORCE synthetic stream test";
    }
    if(!pcm.empty()){
        QByteArray packet("CTF1",4);
        packet.append(reinterpret_cast<const char*>(pcm.data()),qsizetype(pcm.size()));
        if(tfSocket.writeDatagram(packet,QHostAddress::LocalHost,30790)!=packet.size()){
            StopFeedback();return "TRUEFORCE bridge UDP error: "+tfSocket.errorString();
        }
        tfSending=true;tfLast.restart();++tfPackets;
    }
    if(tfSending && tfLast.isValid() && tfLast.elapsed()>80)StopFeedback();
    return tfSending?"TRUEFORCE bridge sending PS5 PCM to localhost:30790 (helper receipt not confirmed)":
        "TRUEFORCE bridge waiting for PS5 haptic PCM";
}
QString RigInput::ToggleMotion(bool startOnly){
    if(!motion)return "Motion unavailable";
    if(startOnly && motion->IsArmed())return motion->Status();
    if(motion->IsArmed()){StopMotion();if(directArmWithMotion && direct)direct->Stop();return motion->Status();}
    motion->Toggle();
    motionUsedMask=motion->IsArmed()?motionReadyMask:0;
    QString msg=motion->Status()+(motion->IsArmed()?" | "+inputStatus:QString());
    if(motion->IsArmed() && directArmWithMotion && direct && !direct->liveArmed)msg+=" | "+ToggleDirectFeedback();
    return msg;
}
void RigInput::StopMotion(){if(motion)motion->Stop();motionUsedMask=0;}
QString RigInput::UpdateMotion(bool active,RigHapticSignal &signal){
    if(!motion)return {};
    if(active && motion->IsArmed() && (motionUsedMask & ~motionReadyMask)){
        motion->Stop();motionUsedMask=0;
        return "Motion disarmed: previously ready axis lost | "+inputStatus;
    }
    if(active && motion->IsArmed())motionUsedMask|=motionReadyMask;
    const auto status=motion->Tick(active,motionSteer,motionGas,motionBrake,signal);
    if(!motion->IsArmed())motionUsedMask=0;
    return status;
}
void RigInput::Configure(bool inStream,QWindow *parent)
{
    ControllerManager::GetInstance();
    RigInput reader(true);
    auto values=Load();
    QDialog dlg;
    dlg.setWindowTitle(inStream?"Chiaki Rig - Live stream settings":"Chiaki Rig - Wheel and pedals");
    if(inStream) {
        dlg.setWindowFlag(Qt::WindowStaysOnTopHint,true);
        dlg.winId();
        if(parent && dlg.windowHandle())dlg.windowHandle()->setTransientParent(parent);
    }
    dlg.resize(1180,780);
    auto *outer=new QVBoxLayout(&dlg);
    if(inStream) {
        auto *notice=new QLabel("PS5 stream stays connected. Game inputs, motion is paused while editing. Save & return applies settings immediately. Release all axes before driving; F9 re-arms motion.");
        notice->setWordWrap(true);
        outer->addWidget(notice);
    }
    auto *enabled=new QCheckBox("Enable wheel and pedal input");
    enabled->setChecked(Enabled());
    outer->addWidget(enabled);
    auto *ffbBox=new QGroupBox("PS5 haptics to wheel (choose one output)");
    auto *ffbLayout=new QVBoxLayout(ffbBox);
    auto *directEnable=new QCheckBox("DirectInput balanced sine vibration (experimental)");
    directEnable->setChecked(DirectFeedbackEnabled());
    ffbLayout->addWidget(directEnable);
    QSettings directSettings("Chiaki","ChiakiRig");
    auto *armTogether=new QCheckBox("Arm live wheel vibration together with Motion (F9)");armTogether->setChecked(directSettings.value("RigDirectFeedbackV1/armWithMotion",false).toBool());ffbLayout->addWidget(armTogether);
    auto *ffbDevice=new QComboBox;
    auto *ffbAxis=new QSpinBox;ffbAxis->setRange(0,15);ffbAxis->setValue(directSettings.value("RigDirectFeedbackV1/axis",0).toInt());
    auto *ffbTarget=new QHBoxLayout;ffbTarget->addWidget(new QLabel("Independent FFB device"));ffbTarget->addWidget(ffbDevice,1);ffbTarget->addWidget(new QLabel("Force axis"));ffbTarget->addWidget(ffbAxis);ffbLayout->addLayout(ffbTarget);
    auto fillFfbDevices=[&](const QString &wanted){
        ffbDevice->clear();ffbDevice->addItem("Select Classic SDL2 wheel...",QString());
        QSet<QString> seen;
        for(const auto &d:reader.devices)if(d.native && d.Attached() && !seen.contains(d.key)){
            seen.insert(d.key);ffbDevice->addItem(d.name,d.key);
        }
        if(!wanted.isEmpty() && ffbDevice->findData(wanted)<0)ffbDevice->addItem(wanted+" (unavailable)",wanted);
        ffbDevice->setCurrentIndex((std::max)(0,ffbDevice->findData(wanted)));
    };
    fillFfbDevices(directSettings.value("RigDirectFeedbackV1/device",values[0].device.startsWith("CLASSIC:")?values[0].device:QString()).toString());
    auto *directRow=new QHBoxLayout;
    auto *directCap=new QDoubleSpinBox;directCap->setRange(0,5);directCap->setDecimals(1);directCap->setSingleStep(0.5);directCap->setSuffix(" %");
    directCap->setValue(directSettings.value("RigDirectFeedbackV1/limit",1.0).toDouble());
    auto *directGain=new QSpinBox;directGain->setRange(1,20);directGain->setSuffix(" x");directGain->setValue(directSettings.value("RigDirectFeedbackV1/boost",4).toInt());
    auto *directFreq=new QSpinBox;directFreq->setRange(20,80);directFreq->setSuffix(" Hz");directFreq->setValue(directSettings.value("RigDirectFeedbackV1/hz",50).toInt());
    directRow->addWidget(new QLabel("Effect limit"));directRow->addWidget(directCap);
    directRow->addWidget(new QLabel("Input gain"));directRow->addWidget(directGain);
    directRow->addWidget(new QLabel("Vibration"));directRow->addWidget(directFreq);
    ffbLayout->addLayout(directRow);
    auto *directHint=new QLabel("Choose the independent [Classic SDL2] FFB device above (RS50 normally axis 0). Keep your existing steering/pedal input assignments. Use the complete bundled DLL. Ctrl+F10 in the focused stream: low-force 5 Hz test. Shift+F10 arms/disarms live FFB; test or focus loss disarms it. Explicit exclusive DirectInput acquisition; no global gain, autocenter, reset or stop-all commands in this output. Driver behavior is not guaranteed. Stop immediately if the wheel pulls or changes resistance. Do not use competing FFB apps.");
    directHint->setWordWrap(true);ffbLayout->addWidget(directHint);
    auto *wheelTest=new QPushButton("Test selected wheel (1 second, max 1%, 20 Hz)");ffbLayout->addWidget(wheelTest);
    auto *wheelTestStatus=new QLabel("Test independent of PS5 and stream hotkeys. Select the dedicated Classic SDL2 FFB device above.");
    wheelTestStatus->setWordWrap(true);wheelTestStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);ffbLayout->addWidget(wheelTestStatus);
    auto *tfEnable=new QCheckBox("Forward original PS5 haptics to TRUEFORCE audio helper");
    tfEnable->setChecked(!directEnable->isChecked() && TrueforceBridgeEnabled());
    ffbLayout->addWidget(tfEnable);
    QObject::connect(directEnable,&QCheckBox::toggled,&dlg,[&](bool on){if(on)tfEnable->setChecked(false);});
    QObject::connect(tfEnable,&QCheckBox::toggled,&dlg,[&](bool on){if(on)directEnable->setChecked(false);});
    auto *ffbStatus=new QLabel("Requires the separate Trueforce For All (TF4ALL) SimHub plugin and a virtual audio output. Select chiaki-rig-haptics.exe as its per-game audio capture process. In this mode TF4ALL handles the wheel. Verify normal centering at low strength. Do not run competing TRUEFORCE senders.");
    ffbStatus->setWordWrap(true);
    ffbLayout->addWidget(ffbStatus);
    auto *tfHelper=new QPushButton("Open TRUEFORCE audio helper");
    ffbLayout->addWidget(tfHelper);
    QObject::connect(tfHelper,&QPushButton::clicked,&dlg,[&]{
        const QString root=QCoreApplication::applicationDirPath();
        const QString program=QDir(root).filePath("chiaki-rig-haptics.exe");
        if(!QFileInfo::exists(program) || !QProcess::startDetached(program,{},root))
            QMessageBox::warning(&dlg,"TRUEFORCE bridge","Helper executable is missing or could not start. Use the complete Windows package.");
    });
    auto *diagFolder=new QPushButton("Open haptic diagnostic folder (RigHaptics_Live.txt)");
    ffbLayout->addWidget(diagFolder);
    QObject::connect(diagFolder,&QPushButton::clicked,&dlg,[]{const QString folder=QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);QDir().mkpath(folder);QDesktopServices::openUrl(QUrl::fromLocalFile(folder));});
    outer->addWidget(ffbBox);
    auto *motionButton=new QPushButton("Motion / SimHub - axes, road feel, haptic frequency trigger");
    outer->addWidget(motionButton);
    QObject::connect(motionButton,&QPushButton::clicked,&dlg,[&]{RigMotion::Configure(&dlg);});
    auto *shakerButton=new QPushButton("Bass Shaker - PS5 haptics to dedicated audio device");
    outer->addWidget(shakerButton);
    QObject::connect(shakerButton,&QPushButton::clicked,&dlg,[&]{RigShaker::Configure(&dlg);});
    auto *instructions=new QLabel("Choose the device and axis, then use Driver range for steering (centered) or a released pedal. Alternatively click Learn and move the control once in either direction. Live raw values and observed min/max below distinguish a frozen input from a rejected assignment. Invert reverses steering. Open Curve to tune each axis and view the live PS5 output.");
    instructions->setWordWrap(true);
    outer->addWidget(instructions);
    auto *refresh=new QPushButton("Refresh USB devices");
    outer->addWidget(refresh);
    QObject::connect(refresh,&QPushButton::clicked,&dlg,[&]{reader.Refresh(true);fillFfbDevices(ffbDevice->currentData().toString());});
    auto *monitor=new QLabel;
    monitor->setWordWrap(true);
    monitor->setTextInteractionFlags(Qt::TextSelectableByMouse);
    outer->addWidget(monitor);
    auto *scroll=new QScrollArea;
    auto *content=new QWidget;
    auto *grid=new QGridLayout(content);
    scroll->setWidgetResizable(true);
    scroll->setWidget(content);
    outer->addWidget(scroll,1);
    struct Row { QComboBox *device; QSpinBox *channel; QLabel *live; QPushButton *learn; };
    QHash<QString,QPair<int,int>> observed;
    auto *result=new QLabel;
    result->setWordWrap(true);
    outer->insertWidget(3,result);
    std::array<Row,BindingCount> rows{};
    int learning=-1;
    std::array<int,128> baseline{}, lows{}, highs{};
    QElapsedTimer learnTime;
    auto fillDevices=[&] {
        reader.Refresh(true);
        for(int i=0;i<BindingCount;++i) {
            auto *combo=rows[i].device;
            combo->blockSignals(true);
            combo->clear();
            combo->addItem("Not assigned",QString());
            QSet<QString> seen;
            for(const auto &d:reader.devices) {
                if(seen.contains(d.key)) continue;
                seen.insert(d.key);
                combo->addItem(d.name,d.key);
            }
            if(!values[i].device.isEmpty() && !seen.contains(values[i].device))
                combo->addItem("Disconnected: "+values[i].device.section('|',1),values[i].device);
            combo->setCurrentIndex(std::max(0,combo->findData(values[i].device)));
            combo->blockSignals(false);
        }
    };
    auto stopLearning=[&] {
        if(learning>=0) rows[learning].learn->setText("Learn");
        learning=-1;
    };
    for(int i=0;i<BindingCount;++i) {
        grid->addWidget(new QLabel(QString::fromLatin1(names[i])),i,0);
        auto &r=rows[i];
        r.device=new QComboBox;
        r.channel=new QSpinBox;
        r.channel->setRange(0,127);
        r.channel->setValue(values[i].channel);
        r.learn=new QPushButton("Learn");
        r.live=new QLabel("-");
        grid->addWidget(r.device,i,1);
        grid->addWidget(r.channel,i,2);
        grid->addWidget(r.learn,i,3);
        grid->addWidget(r.live,i,4);
        if(i<AxisCount) {
            auto *driver=new QPushButton("Driver range");
            grid->addWidget(driver,i,5);
            QObject::connect(driver,&QPushButton::clicked,&dlg,[&,i]{
                stopLearning();
                reader.Sample();
                auto &b=values[i];
                auto *joy=reader.Find(b.device);
                if(!joy || b.channel>=joy->Axes()) {result->setText("No valid device/axis selected");return;}
                const int raw=joy->Axis(b.channel);
                if(i==0) {
                    if(std::abs(raw)>4096) {result->setText("Center the wheel before using its driver range.");return;}
                    b.rest=0; b.negative=-32768; b.positive=32767; b.captures=7;
                } else {
                    if(std::abs(raw)<24576) {result->setText("Released pedal is not near an axis endpoint. Use Learn instead.");return;}
                    b.rest=raw; b.positive=raw>0?-32768:32767; b.captures=5;
                }
                result->setText(QString("%1: driver range assigned; confirm the live output moves correctly.").arg(QString::fromLatin1(names[i])));
            });
            auto *curveButton=new QPushButton("Curve");
            grid->addWidget(curveButton,i,7);
            QObject::connect(curveButton,&QPushButton::clicked,&dlg,[&,i]{
                stopLearning();
                QDialog curveDlg(&dlg);
                curveDlg.setWindowTitle(QString("Response curve - %1").arg(QString::fromLatin1(names[i])));
                curveDlg.resize(640,610);
                Binding draft=values[i];
                auto *layout=new QVBoxLayout(&curveDlg);
                auto *desc=new QLabel("The graph and live marker use the same mapping as Remote Play. Exponent below 1 makes small movements stronger; above 1 softens them. Saturation sets where full controller output begins. Minimum output can compensate for a game's deadzone.");
                desc->setWordWrap(true);
                layout->addWidget(desc);
                auto *graph=new CurveGraph(i==0,&curveDlg);
                graph->curve=[&](double input){return CurveValue(draft,i,input);};
                layout->addWidget(graph,1);
                auto *live=new QLabel;
                live->setWordWrap(true);
                layout->addWidget(live);
                auto *bar=new QProgressBar;
                bar->setRange(i==0?-32767:0,i==0?32767:255);
                bar->setTextVisible(false);
                layout->addWidget(bar);
                auto *form=new QFormLayout;
                layout->addLayout(form);
                auto addControl=[&](const QString &label,double &field,double low,double high,double step,const QString &suffix) {
                    auto *row=new QWidget;
                    auto *h=new QHBoxLayout(row);
                    h->setContentsMargins(0,0,0,0);
                    auto *slider=new QSlider(Qt::Horizontal);
                    auto *spin=new QDoubleSpinBox;
                    const int scale=100;
                    slider->setRange(qRound(low*scale),qRound(high*scale));
                    slider->setSingleStep(qRound(step*scale));
                    spin->setRange(low,high);spin->setDecimals(2);spin->setSingleStep(step);spin->setSuffix(suffix);
                    spin->setValue(field);slider->setValue(qRound(field*scale));
                    h->addWidget(slider,1);h->addWidget(spin);
                    form->addRow(label,row);
                    auto *ptr=&field;
                    QObject::connect(spin,&QDoubleSpinBox::valueChanged,&curveDlg,[=](double v){*ptr=v;slider->setValue(qRound(v*scale));graph->update();});
                    QObject::connect(slider,&QSlider::valueChanged,&curveDlg,[=](int v){spin->setValue(v/double(scale));});
                    return spin;
                };
                if(draft.deadzone<0)draft.deadzone=i==0?1.5:2.0;
                auto *gamma=addControl("Response exponent",draft.gamma,0.25,3.0,0.05,"");
                auto *dead=addControl("Input deadzone",draft.deadzone,0,20,0.5," %");
                auto *sat=addControl("Full output at",draft.saturation,30,100,1," %");
                auto *minimum=addControl("Minimum output",draft.minOutput,0,30,1," %");
                if(i==0) {
                    auto *range=new QSpinBox;
                    range->setRange(180,2160);range->setSingleStep(30);range->setValue(draft.wheelRange);range->setSuffix(" deg");
                    form->addRow("Wheel range (match G HUB)",range);
                    QObject::connect(range,&QSpinBox::valueChanged,&curveDlg,[&](int n){draft.wheelRange=n;});
                }
                auto *presets=new QHBoxLayout;
                layout->addLayout(presets);
                auto preset=[&](const QString &label,double g){
                    auto *button=new QPushButton(label);
                    presets->addWidget(button);
                    QObject::connect(button,&QPushButton::clicked,&curveDlg,[=]{gamma->setValue(g);});
                };
                preset("Responsive",0.65);preset("Linear",1.0);preset("Precise",1.65);
                auto *reset=new QPushButton("Reset");
                presets->addWidget(reset);
                QObject::connect(reset,&QPushButton::clicked,&curveDlg,[=]{gamma->setValue(1);dead->setValue(i==0?1.5:2);sat->setValue(100);minimum->setValue(0);});
                auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
                layout->addWidget(buttons);
                QObject::connect(buttons,&QDialogButtonBox::accepted,&curveDlg,&QDialog::accept);
                QObject::connect(buttons,&QDialogButtonBox::rejected,&curveDlg,&QDialog::reject);
                QTimer preview;
                auto tick=[&]{
                    auto *joy=reader.Find(draft.device);
                    graph->connected=joy && draft.channel>=0 && draft.channel<joy->Axes() && AxisValid(draft,i);
                    graph->input=graph->connected?RawAxisValue(draft,i,joy->Axis(draft.channel)):0;
                    graph->output=CurveValue(draft,i,graph->input);
                    const int sent=qRound(graph->output*(i==0?32767:255));
                    bar->setValue(sent);
                    if(!graph->connected) live->setText("No valid live axis. Assign the device and axis first.");
                    else if(i==0) live->setText(QString("Wheel: %1% (~%2 deg)  |  Left stick X: %3%  (%4 / 32767)")
                        .arg(graph->input*100,0,'f',1).arg(graph->input*draft.wheelRange/2.0,0,'f',1).arg(graph->output*100,0,'f',1).arg(sent));
                    else live->setText(QString("Pedal: %1%  |  %2: %3%  (%4 / 255)")
                        .arg(graph->input*100,0,'f',1).arg(i==1?"R2":i==2?"L2":"R1 threshold").arg(graph->output*100,0,'f',1).arg(sent));
                    graph->update();
                };
                QObject::connect(&preview,&QTimer::timeout,&curveDlg,tick);
                tick();preview.start(30);
                if(curveDlg.exec()==QDialog::Accepted) values[i]=draft;
            });
            if(i==0) {
                auto *invert=new QPushButton("Invert");
                grid->addWidget(invert,i,6);
                QObject::connect(invert,&QPushButton::clicked,&dlg,[&]{
                    if(AxisValid(values[0],0)) {std::swap(values[0].negative,values[0].positive); result->setText("Steering direction reversed");}
                });
            }
        }
        QObject::connect(r.device,&QComboBox::currentIndexChanged,&dlg,[&,i](int){
            stopLearning();
            values[i].device=rows[i].device->currentData().toString();
            values[i].captures=0;
        });
        QObject::connect(r.channel,&QSpinBox::valueChanged,&dlg,[&,i](int n){
            values[i].channel=n; values[i].captures=0;
        });
        QObject::connect(r.learn,&QPushButton::clicked,&dlg,[&,i]{
            stopLearning();
            auto *joy=reader.Find(values[i].device);
            if(!joy) { rows[i].live->setText("Select a connected device"); return; }
            reader.Sample();
            if(!joy->Attached()) return;
            baseline.fill(0);
            lows.fill(0); highs.fill(0);
            const int count=i<AxisCount?joy->Axes():joy->Buttons();
            for(int n=0;n<std::min(count,128);++n)
                baseline[n]=i<AxisCount?joy->Axis(n):joy->Button(n);
            lows=baseline; highs=baseline;
            learning=i; learnTime.restart(); rows[i].learn->setText("Move / press...");
            result->setText("Learning: move the desired control only.");
        });

    }
    fillDevices();
    QObject::connect(refresh,&QPushButton::clicked,&dlg,[&]{stopLearning();fillDevices();});
    QTimer timer;
    QObject::connect(&timer,&QTimer::timeout,&dlg,[&]{
        reader.Refresh();
        reader.Sample();
        if(learning>=0) {
            auto *joy=reader.Find(values[learning].device);
            if(!joy) stopLearning();
            else {
                const int count=std::min(128,learning<AxisCount?joy->Axes():joy->Buttons());
                if(learning<AxisCount) {
                    const int duration=8000;
                    for(int n=0;n<count;++n) {
                        const int raw=joy->Axis(n);
                        lows[n]=std::min(lows[n],raw); highs[n]=std::max(highs[n],raw);
                    }
                    rows[learning].learn->setText(QString("Move %1s").arg(std::max<qint64>(0,duration-learnTime.elapsed())/1000.0,0,'f',1));
                    if(learnTime.elapsed()>=duration) {
                        int best=-1, score=0;
                        for(int n=0;n<count;++n) {
                            const int left=baseline[n]-lows[n],right=highs[n]-baseline[n];
                            const int range=std::max(left,right);
                            if(range<1024)continue;
                            if(learning==0 && std::abs(baseline[n])>4096)continue;
                            if(range>score){score=range;best=n;}
                        }
                        if(best>=0) {
                            auto &b=values[learning];
                            rows[learning].channel->setValue(best);
                            b.channel=best;b.rest=baseline[best];
                            if(learning==0) {
                                b.rest=0; b.negative=-32768; b.positive=32767; b.captures=7;
                            } else {
                                const int direction=(highs[best]-b.rest>=b.rest-lows[best])?1:-1;
                                b.positive=direction>0?32767:-32768;
                                b.captures=5;
                            }
                            result->setText(QString("Assigned %1, axis %2; observed %3 to %4").arg(QString::fromLatin1(names[learning])).arg(best).arg(lows[best]).arg(highs[best]));
                        }
                        const int row=learning;
                        stopLearning();
                        if(best<0) {
                            int largest=0;
                            for(int n=0;n<count;++n) largest=std::max(largest,highs[n]-lows[n]);
                            rows[row].learn->setText("Learn again");
                            result->setText(largest==0?"No raw axis changes received from the selected device. This is a device-read problem, not calibration.":QString("Raw axes changed (largest span %1), but no eligible axis was found. Select the moving axis directly and use Driver range.").arg(largest));
                        }
                    }
                } else {
                    int best=-1;
                    for(int n=0;n<count;++n) if(joy->Button(n)&&!baseline[n]){best=n;break;}
                    if(best>=0){rows[learning].channel->setValue(best);stopLearning();}
                    else if(learnTime.elapsed()>12000)stopLearning();
                }
            }
        }
        QStringList summary;
        for(const auto &d:reader.devices) {
            if(!d.Attached()) {
                if(d.native) summary<<d.name+" | disconnected";
                continue;
            }
            QStringList axes, held;
            for(int a=0;a<std::min(16,d.Axes());++a) {
                const int raw=d.Axis(a);
                const QString key=d.key+"#"+QString::number(a);
                auto range=observed.value(key,qMakePair(raw,raw));
                range.first=std::min(range.first,raw);range.second=std::max(range.second,raw);
                observed.insert(key,range);
                axes<<QString("%1:%2 [%3..%4]").arg(a).arg(raw).arg(range.first).arg(range.second);
            }
            for(int b=0;b<std::min(128,d.Buttons());++b)
                if(d.Button(b)) held<<QString::number(b);
            summary<<d.name+" | axes "+axes.join(" ")+" | pressed "+held.join(",");
        }
        if(reader.native && !reader.native->api->initialized) summary.prepend("Classic SDL2: "+reader.native->api->error);
        monitor->setText(summary.isEmpty()?"No raw racing devices detected. Check USB connection and PC mode.":summary.join("\n"));
        for(int i=0;i<BindingCount;++i) {
            const auto &b=values[i];
            auto *joy=reader.Find(b.device);
            QString msg="Not assigned";
            if(!b.device.isEmpty()) {
                if(!joy) msg="Offline / ambiguous";
                else if(i<AxisCount && b.channel<joy->Axes()) {
                    const int raw=joy->Axis(b.channel);
                    msg=AxisValid(b,i)?QString("%1 | %2% -> %3%").arg(raw).arg(qRound(RawAxisValue(b,i,raw)*100)).arg(qRound(AxisValue(b,i,raw)*100)):QString("%1 | Learn once").arg(raw);
                } else if(i>=AxisCount && b.channel<joy->Buttons())
                    msg=joy->Button(b.channel)?"Pressed":"Released";
                else msg="Invalid index";
            }
            rows[i].live->setText(msg);
        }
    });
    timer.start(20);
    // Independent, manually triggered finite wheel test. Never changes the saved mode or gain.
    RigDirectFeedback localTest;
    QTimer wheelTestTimer;wheelTestTimer.setInterval(8);wheelTestTimer.setTimerType(Qt::PreciseTimer);
    QElapsedTimer wheelTestClock;
    QString wheelTestDevice;int wheelTestAxis=0;
    double wheelTestForce=0;
    auto stopWheelTest=[&](const QString &reason){
        wheelTestTimer.stop();localTest.ReadStatus();localTest.Stop();
        wheelTest->setText("Test selected wheel (1 second, max 1%, 20 Hz)");
        const QString report=reason+"\n"+localTest.status+"\n"+localTest.driverState+
            QString("\nAccepted bursts: %1 (not proof of physical vibration)").arg(localTest.bursts);
        wheelTestStatus->setText(report);
        const QString folder=QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        QDir().mkpath(folder);
        QFile file(QDir(folder).filePath("RigWheel_Test.txt"));
        if(file.open(QIODevice::WriteOnly|QIODevice::Truncate))file.write(report.toUtf8());
    };
    QObject::connect(&wheelTestTimer,&QTimer::timeout,&dlg,[&]{
        if(!dlg.isActiveWindow()){stopWheelTest("Stopped: settings lost focus");return;}
        const auto &b=values[0];
        auto *d=reader.Find(wheelTestDevice);
        auto *input=reader.Find(b.device);
        if(ffbDevice->currentData().toString()!=wheelTestDevice || ffbAxis->value()!=wheelTestAxis || !FeedbackCentered(d,wheelTestAxis,b.wheelRange) ||
           !input || !AxisValid(b,0) || b.channel<0 || b.channel>=input->Axes() || std::abs(RawAxisValue(b,0,input->Axis(b.channel))*b.wheelRange/2.0)>15){
            stopWheelTest("Stopped: steering moved, changed or disconnected");return;
        }
        localTest.ReadStatus();
        if(wheelTestClock.elapsed()>=1000){stopWheelTest("Test finished");return;}
        if(!localTest.Play(d->native,wheelTestAxis,wheelTestForce,20)){stopWheelTest("Test failed");return;}
        wheelTestStatus->setText(localTest.status+"\n"+localTest.driverState);
    });
    QObject::connect(wheelTest,&QPushButton::clicked,&dlg,[&]{
        if(wheelTestTimer.isActive()){stopWheelTest("Manually stopped");return;}
        if(tfEnable->isChecked()){wheelTestStatus->setText("Disable TRUEFORCE bridge and any competing FFB sender before testing.");return;}
        const auto &b=values[0];auto *input=reader.Find(b.device);auto *d=reader.Find(ffbDevice->currentData().toString());
        if(!d || !d->native || ffbAxis->value()>=d->Axes() || !input || !AxisValid(b,0) || b.channel<0 || b.channel>=input->Axes()){
            wheelTestStatus->setText("Test unavailable: choose Classic SDL2 FFB output and retain a calibrated steering input.");return;
        }
        if(!FeedbackCentered(d,ffbAxis->value(),b.wheelRange) || std::abs(RawAxisValue(b,0,input->Axis(b.channel))*b.wheelRange/2.0)>15){
            wheelTestStatus->setText("Center the wheel before testing.");return;
        }
        wheelTestForce=(std::min)(0.01,directCap->value()/100.0);
        if(wheelTestForce<=0){wheelTestStatus->setText("Set a nonzero effect limit first.");return;}
        if(QMessageBox::question(&dlg,"Low force wheel test","Stop other FFB applications and disable motion actuators. Keep hands clear of the wheel and stop if it pulls or resistance changes. Run a one-second low-force test?")!=QMessageBox::Yes)return;
        localTest.Stop();localTest.fault=false;localTest.bursts=0;localTest.driverReportedPlaying=false;localTest.driverState="No effect started";
        wheelTestDevice=ffbDevice->currentData().toString();wheelTestAxis=ffbAxis->value();wheelTestClock.start();
        wheelTest->setText("Stop wheel test");wheelTestTimer.start();
    });
    QObject::connect(&dlg,&QDialog::finished,&dlg,[&](int){if(wheelTestTimer.isActive())stopWheelTest("Dialog closed");});
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel);
    if(inStream)buttons->button(QDialogButtonBox::Save)->setText("Save & return to game");
    outer->addWidget(buttons);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dlg,[&]{
        if(directEnable->isChecked() && ffbDevice->currentData().toString().isEmpty()){
            QMessageBox::warning(&dlg,"FFB output","Choose the independent Classic SDL2 FFB device, or disable DirectInput vibration.");return;
        }
        if(enabled->isChecked()) {
            QStringList invalid;
            int valid=0;
            for(int i=0;i<AxisCount;++i) {
                auto *joy=reader.Find(values[i].device);
                if(joy && values[i].channel<joy->Axes() && AxisValid(values[i],i)) ++valid;
                else if(!values[i].device.isEmpty()) invalid<<QString::fromLatin1(names[i]);
            }
            if(!valid) {QMessageBox::warning(&dlg,"No usable axes","Assign at least one usable axis first.");return;}
            if(!invalid.isEmpty() && QMessageBox::question(&dlg,"Incomplete assignments","These axes will stay neutral until assigned correctly:\n"+invalid.join("\n")+"\nSave the working axes anyway?")!=QMessageBox::Yes)return;
        }
        dlg.accept();
    });
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
    if(dlg.exec()==QDialog::Accepted) {
        Save(values,enabled->isChecked());
        QSettings ffbSettings("Chiaki","ChiakiRig");
        ffbSettings.setValue("RigFeedbackV1/enabled",false);
        ffbSettings.setValue("RigDirectFeedbackV1/enabled",directEnable->isChecked());
        ffbSettings.setValue("RigDirectFeedbackV1/limit",directCap->value());
        ffbSettings.setValue("RigDirectFeedbackV1/boost",directGain->value());
        ffbSettings.setValue("RigDirectFeedbackV1/hz",directFreq->value());
        ffbSettings.setValue("RigDirectFeedbackV1/device",ffbDevice->currentData().toString());
        ffbSettings.setValue("RigDirectFeedbackV1/armWithMotion",armTogether->isChecked());
        ffbSettings.setValue("RigDirectFeedbackV1/axis",ffbAxis->value());
        ffbSettings.setValue("RigTrueforceBridgeV1/enabled",tfEnable->isChecked());
        ffbSettings.sync();
        QMetaObject::invokeMethod(ControllerManager::GetInstance(),"UpdateAvailableControllers",Qt::DirectConnection);
    }
}
#endif
