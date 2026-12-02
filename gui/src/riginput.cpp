// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#include "riginput.h"
#if defined(Q_OS_WIN) && defined(CHIAKI_GUI_ENABLE_SDL_GAMECONTROLLER)
#include "controllermanager.h"
#include "rigmotion.h"
#include <QLibrary>
#include <QCoreApplication>
#include <QDir>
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
    bool initialized=false, hapticInitialized=false;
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
    RIG_SDL_FUNCTION(JoystickIsHaptic);
    RIG_SDL_FUNCTION(JoystickHasRumble);
    RIG_SDL_FUNCTION(JoystickRumble);
    RIG_SDL_FUNCTION(HapticOpenFromJoystick);
    RIG_SDL_FUNCTION(HapticQuery);
    RIG_SDL_FUNCTION(HapticNewEffect);
    RIG_SDL_FUNCTION(HapticUpdateEffect);
    RIG_SDL_FUNCTION(HapticRunEffect);
    RIG_SDL_FUNCTION(HapticStopEffect);
    RIG_SDL_FUNCTION(HapticDestroyEffect);
    RIG_SDL_FUNCTION(HapticClose);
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
#define OPTIONAL(name) name = reinterpret_cast<decltype(name)>(library.resolve("SDL_" #name))
        OPTIONAL(JoystickHasRumble); OPTIONAL(JoystickRumble);
        OPTIONAL(JoystickIsHaptic); OPTIONAL(HapticOpenFromJoystick); OPTIONAL(HapticQuery);
        OPTIONAL(HapticNewEffect); OPTIONAL(HapticUpdateEffect); OPTIONAL(HapticRunEffect);
        OPTIONAL(HapticStopEffect); OPTIONAL(HapticDestroyEffect); OPTIONAL(HapticClose);
#undef OPTIONAL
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
    bool InitHaptic() {
        if(hapticInitialized)return true;
        if(!initialized || !JoystickIsHaptic || !HapticOpenFromJoystick || !HapticQuery || !HapticNewEffect || !HapticUpdateEffect || !HapticRunEffect || !HapticStopEffect || !HapticDestroyEffect || !HapticClose)return false;
        hapticInitialized=InitSubSystem(SDL_INIT_HAPTIC)==0;
        return hapticInitialized;
    }
    void Sample() { if(initialized) {PumpEvents();JoystickUpdate();} }
    ~ClassicSDL() { if(hapticInitialized)QuitSubSystem(SDL_INIT_HAPTIC);if(initialized) QuitSubSystem(SDL_INIT_JOYSTICK|SDL_INIT_GAMECONTROLLER|SDL_INIT_EVENTS); }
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

struct RigWheelFeedback {
    std::shared_ptr<NativeRigDevice> classic;
    SDL_Joystick *wheel=nullptr;
    SDL_Haptic *haptic=nullptr;
    int effectId=-1;
    SDL_HapticEffect effect{};
    QElapsedTimer lastRun,lastUpdate,retry;
    QString status="FFB not initialized";
    bool running=false,rumble=false,mainHapticInit=false;
    // The chosen input handle and its corresponding SDL library must match.
    // Classic SDL2 handles are never passed to SDL2-compat (or vice versa).
#define FFB_CALL(fn,...) (classic ? classic->api->fn(__VA_ARGS__) : SDL_##fn(__VA_ARGS__))
    ~RigWheelFeedback(){Close();}
    QString Error(const QString &prefix) {
        const char *err=FFB_CALL(GetError);
        return prefix+": "+QString::fromUtf8(err?err:"unknown");
    }
    void Stop() {
        if(wheel && running) {
            if(rumble) FFB_CALL(JoystickRumble,wheel,0,0,0);
            else if(haptic && effectId>=0) FFB_CALL(HapticStopEffect,haptic,effectId);
        }
        running=false;lastRun.invalidate();
    }
    void Close() {
        Stop();
        if(haptic) {
            if(effectId>=0)FFB_CALL(HapticDestroyEffect,haptic,effectId);
            FFB_CALL(HapticClose,haptic);
        }
        haptic=nullptr;effectId=-1;rumble=false;
        if(wheel && !classic) SDL_JoystickClose(wheel);
        wheel=nullptr;classic.reset();lastUpdate.invalidate();
        if(mainHapticInit) {SDL_QuitSubSystem(SDL_INIT_HAPTIC);mainHapticInit=false;}
    }
    bool Open(SDL_Joystick *selected,const std::shared_ptr<NativeRigDevice> &native,const QString &name) {
        SDL_Joystick *wanted=native?native->handle:selected;
        if(wheel==wanted && classic==native && (rumble || (haptic && effectId>=0)))return true;
        Close();classic=native;
        if(!wanted){status="FFB: steering device not connected";return false;}
        if(classic)wheel=classic->handle;
        else {
            // Own a second SDL reference to the exact selected device, so hot
            // unplug or a controller-list refresh cannot leave a dangling handle.
            const auto id=SDL_JoystickInstanceID(selected);
            for(int i=0;i<SDL_NumJoysticks();++i) {
                if(SDL_JoystickGetDeviceInstanceID(i)==id) {wheel=SDL_JoystickOpen(i);break;}
            }
        }
        if(!wheel){status="FFB: cannot retain selected joystick";Close();return false;}
        const QString backend=classic?"Classic SDL2":"SDL (same as steering)";
        QString reason;
        bool hapticReady=false;
        if(classic)hapticReady=classic->api->InitHaptic();
        else {
            mainHapticInit=SDL_InitSubSystem(SDL_INIT_HAPTIC)==0;
            hapticReady=mainHapticInit;
        }
        if(!hapticReady)reason=Error("Haptic initialization failed");
        else if(FFB_CALL(JoystickIsHaptic,wheel)!=1)reason=Error("JoystickIsHaptic reports no FFB");
        else {
            haptic=FFB_CALL(HapticOpenFromJoystick,wheel);
            if(!haptic)reason=Error("HapticOpenFromJoystick failed");
            else {
                const unsigned caps=FFB_CALL(HapticQuery,haptic);
                if(caps&SDL_HAPTIC_SINE) {
                    effect={};
                    effect.type=SDL_HAPTIC_SINE;
                    effect.periodic.direction.type=SDL_HAPTIC_STEERING_AXIS;
                    effect.periodic.length=80;
                    effect.periodic.period=25;
                    effect.periodic.magnitude=0;
                    effectId=FFB_CALL(HapticNewEffect,haptic,&effect);
                    if(effectId>=0) {
                        status=QString("FFB ready: %1 | %2 | sine (0x%3)").arg(name,backend).arg(caps,0,16);
                        return true;
                    }
                    reason=Error("Sine effect creation failed");
                } else reason=QString("Sine unsupported (0x%1)").arg(caps,0,16);
                FFB_CALL(HapticClose,haptic);haptic=nullptr;
            }
        }
        // Some HIDAPI wheels expose rumble but not the SDL haptic interface.
        // Fall back only if this exact device advertises that capability.
        const bool hasRumble=classic?(classic->api->JoystickHasRumble && classic->api->JoystickRumble &&
            classic->api->JoystickHasRumble(wheel)):SDL_JoystickHasRumble(wheel);
        if(hasRumble) {
            rumble=true;status="Rumble ready: "+name+" | "+backend+" | "+reason;return true;
        }
        status="FFB unavailable: "+backend+" | "+reason+" | no joystick rumble";
        Close();return false;
    }
    bool Play(double fraction,double hz,bool test=false) {
        if(!wheel || (!rumble && (!haptic||effectId<0)))return false;
        if(!FFB_CALL(JoystickGetAttached,wheel)){Close();status="FFB: wheel disconnected";return false;}
        fraction=std::clamp(fraction,0.0,test?0.02:0.10);
        if(fraction<0.0001){Stop();return true;}
        if(rumble) {
            if(!lastRun.isValid()||lastRun.elapsed()>=20||test) {
                const auto strength=static_cast<Uint16>(std::lround(fraction*65535));
                if(FFB_CALL(JoystickRumble,wheel,strength,strength,test?150u:80u)<0) {
                    status=Error("Joystick rumble failed");Close();return false;
                }
                running=true;lastRun.restart();
            }
            return true;
        }
        const auto magnitude=static_cast<Sint16>(std::lround(fraction*32767));
        const auto period=static_cast<Uint16>(std::lround(1000/std::clamp(hz,30.0,80.0)));
        if(!lastUpdate.isValid()||lastUpdate.elapsed()>=20||test) {
            if(effect.periodic.magnitude!=magnitude || effect.periodic.period!=period ||
               effect.periodic.length!=(test?150u:80u)) {
                effect.periodic.magnitude=magnitude;effect.periodic.period=period;
                effect.periodic.length=test?150:80;
                if(FFB_CALL(HapticUpdateEffect,haptic,effectId,&effect)<0) {
                    status=Error("FFB update failed");Close();return false;
                }
            }
            lastUpdate.restart();
        }
        if(!running||!lastRun.isValid()||lastRun.elapsed()>=55||test) {
            if(FFB_CALL(HapticRunEffect,haptic,effectId,1)<0){status=Error("FFB playback failed");Close();return false;}
            running=true;lastRun.restart();
        }
        return true;
    }
#undef FFB_CALL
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
    return ok && RigHapticSignal::SelfTest() && RigMotion::SelfTest() && AxisValue(steering,0,-32768)==-1 && AxisValue(steering,0,32767)==1 &&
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
RigInput::RigInput(bool preview) : bindings(Load()), feedback(std::make_unique<RigWheelFeedback>()), motion(std::make_unique<RigMotion>())
{
    if(preview || std::any_of(bindings.begin(),bindings.end(),[](const Binding &b){return b.device.startsWith("CLASSIC:");}))
        native=std::make_unique<NativeRigContext>();
    QSettings s("Chiaki","ChiakiRig");
    feedbackEnabled=s.value("RigFeedbackV1/enabled",false).toBool();
    feedbackLimit=std::clamp(s.value("RigFeedbackV1/limit",3).toInt(),0,10);
    feedbackBoost=std::clamp(s.value("RigFeedbackV1/boost",4).toInt(),1,20);
    Refresh(true);Sample();
}
RigInput::~RigInput()
{
    motion.reset();
    feedback.reset();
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
    motionAxesReady=active;
    QStringList issues;
    motionSteer=motionGas=motionBrake=0;
    for(int i=0;i<BindingCount;++i) {
        const auto &b=bindings[i];
        auto *joy=active?Find(b.device):nullptr;
        if(!joy || b.channel<0) { if(i<3){motionAxesReady=false;issues<<QString::fromLatin1(names[i])+(b.device.isEmpty()?": unassigned":": offline/ambiguous");}armed[i]=false; continue; }
        if(i<AxisCount) {
            if(b.channel>=joy->Axes() || !AxisValid(b,i)) {if(i<3){motionAxesReady=false;issues<<QString::fromLatin1(names[i])+": invalid assignment";}armed[i]=false;continue;}
            const auto v=AxisValue(b,i,joy->Axis(b.channel));
            if(!armed[i]) {
                if(std::abs(RawAxisValue(b,i,joy->Axis(b.channel)))<=0.05 && std::abs(v)<=0.05) armed[i]=true;
                else {if(i<3){motionAxesReady=false;issues<<QString::fromLatin1(names[i])+": release/center first";}continue;}
            }
            const double physical=RawAxisValue(b,i,joy->Axis(b.channel));
            if(i==0)motionSteer=physical;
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
    inputStatus=!active?"Rig input paused":issues.isEmpty()?"Wheel and pedals ready":issues.join(" | ");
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
    MergeAxes(state,steering,throttle,brake,buttons);
}
QString RigInput::InputStatus() const {return inputStatus;}
void RigInput::StopFeedback()
{
    if(feedback)feedback->Close();
}
QString RigInput::UpdateFeedback(const RigHapticSignal::Reading &reading,bool active)
{
    if(!feedbackEnabled||!active||!reading.fresh) {
        if(feedback)feedback->Stop();
        return feedbackEnabled?(active?"FFB waiting for PS5 haptics":"FFB paused"):"FFB disabled";
    }
    // Output must target the explicitly configured steering device.
    auto *selected=Find(bindings[0].device);
    if(!selected || !AxisValid(bindings[0],0)) {
        StopFeedback();return "FFB: steering not connected";
    }
    const QString name=selected->name.toLower();
    if(!name.contains("rs50") && !name.contains("racing wheel") && !name.contains("g pro") && !name.contains("g29") && !name.contains("g923") && !name.contains("g920")) {
        StopFeedback();return "FFB: unrecognized wheel, output blocked";
    }
    if(!feedback->wheel && feedback->retry.isValid() && feedback->retry.elapsed()<2000)
        return feedback->status;
    if(!feedback->Open(selected->handle,selected->native,selected->name)) {
        feedback->retry.restart();return feedback->status;
    }
    if(!feedback->Play(RigHapticSignal::Strength(reading,feedbackLimit,feedbackBoost),reading.hz))
        feedback->retry.restart();
    return feedback->status;
}
QString RigInput::ToggleMotion(){
    if(!motion)return "Motion unavailable";
    if(motion->IsArmed() || motionAxesReady) {motion->Toggle();return motion->Status();}
    return "Motion not armed: "+inputStatus;
}
void RigInput::StopMotion(){if(motion)motion->Stop();}
QString RigInput::UpdateMotion(bool active,RigHapticSignal &signal){return motion?motion->Tick(active && motionAxesReady,motionSteer,motionGas,motionBrake,signal):QString();}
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
        auto *notice=new QLabel("PS5 stream stays connected. Game inputs, automatic FFB and motion are paused while editing. Save & return applies settings immediately. Release all axes before driving; F9 re-arms motion.");
        notice->setWordWrap(true);
        outer->addWidget(notice);
    }
    auto *enabled=new QCheckBox("Enable wheel and pedal input");
    enabled->setChecked(Enabled());
    outer->addWidget(enabled);
    auto *ffbBox=new QGroupBox("PS5 haptics to wheel (experimental periodic FFB)");
    auto *ffbLayout=new QHBoxLayout(ffbBox);
    auto *ffbEnabled=new QCheckBox("Enable");
    ffbEnabled->setChecked(reader.feedbackEnabled);
    ffbLayout->addWidget(ffbEnabled);
    auto *ffbLimit=new QSpinBox;
    ffbLimit->setRange(0,10);ffbLimit->setValue(reader.feedbackLimit);ffbLimit->setSuffix(" %");
    ffbLimit->setToolTip("Maximum nominal motor command, not calibrated Nm. Start low.");
    ffbLayout->addWidget(new QLabel("Force limit"));ffbLayout->addWidget(ffbLimit);
    auto *ffbBoost=new QSpinBox;
    ffbBoost->setRange(1,20);ffbBoost->setValue(reader.feedbackBoost);ffbBoost->setSuffix(" x");
    ffbLayout->addWidget(new QLabel("Signal gain"));ffbLayout->addWidget(ffbBoost);
    auto *ffbTest=new QPushButton("Test (2% / 150 ms)");
    ffbLayout->addWidget(ffbTest);
    auto *ffbStatus=new QLabel("Uses the same SDL device as steering. Sine FFB or supported rumble. TRUEFORCE not yet supported.");
    ffbStatus->setWordWrap(true);
    ffbLayout->addWidget(ffbStatus,1);
    outer->addWidget(ffbBox);
    auto *motionButton=new QPushButton("Motion / SimHub - axes, road feel, haptic frequency trigger");
    outer->addWidget(motionButton);
    QObject::connect(motionButton,&QPushButton::clicked,&dlg,[&]{RigMotion::Configure(&dlg);});
    QObject::connect(ffbTest,&QPushButton::clicked,&dlg,[&]{
        reader.Refresh(true);reader.Sample();reader.StopFeedback();
        auto *d=reader.Find(values[0].device);
        if(!d){ffbStatus->setText("Select the connected steering wheel first.");return;}
        const QString name=d->name.toLower();
        if(!name.contains("rs50")&&!name.contains("racing wheel")&&!name.contains("g pro")&&!name.contains("g29")&&!name.contains("g923")&&!name.contains("g920")){
            ffbStatus->setText("Unrecognized wheel; test blocked.");return;
        }
        if(reader.feedback->Open(d->handle,d->native,d->name))reader.feedback->Play(0.02,40,true);
        ffbStatus->setText(reader.feedback->status);
        QTimer::singleShot(180,&dlg,[&]{reader.StopFeedback();});
    });
    auto *instructions=new QLabel("Choose the device and axis, then use Driver range for steering (centered) or a released pedal. Alternatively click Learn and move the control once in either direction. Live raw values and observed min/max below distinguish a frozen input from a rejected assignment. Invert reverses steering. Open Curve to tune each axis and view the live PS5 output.");
    instructions->setWordWrap(true);
    outer->addWidget(instructions);
    auto *refresh=new QPushButton("Refresh USB devices");
    outer->addWidget(refresh);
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
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel);
    if(inStream)buttons->button(QDialogButtonBox::Save)->setText("Save & return to game");
    outer->addWidget(buttons);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dlg,[&]{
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
        ffbSettings.setValue("RigFeedbackV1/enabled",ffbEnabled->isChecked());
        ffbSettings.setValue("RigFeedbackV1/limit",ffbLimit->value());
        ffbSettings.setValue("RigFeedbackV1/boost",ffbBoost->value());
        ffbSettings.sync();
        QMetaObject::invokeMethod(ControllerManager::GetInstance(),"UpdateAvailableControllers",Qt::DirectConnection);
    }
}
#endif
