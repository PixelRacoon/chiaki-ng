// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#include "riginput.h"
#if defined(Q_OS_WIN) && defined(CHIAKI_GUI_ENABLE_SDL_GAMECONTROLLER)
#include "controllermanager.h"
#include <QLibrary>
#include <QCoreApplication>
#include <QDir>
#include <QMessageBox>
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
        RESOLVE(JoystickGetDeviceType); RESOLVE(IsGameController); RESOLVE(JoystickNumAxes);
        RESOLVE(JoystickNumButtons); RESOLVE(JoystickGetAxis); RESOLVE(JoystickGetButton);
        RESOLVE(GetError); RESOLVE(GetVersion); RESOLVE(JoystickAttachVirtual);
        RESOLVE(JoystickDetachVirtual); RESOLVE(JoystickSetVirtualAxis);
#undef RESOLVE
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
            if(lower.contains("dualsense")||lower.contains("dualshock")||lower.contains("wireless controller")||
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
    return ok && AxisValue(steering,0,-32768)==-1 && AxisValue(steering,0,32767)==1 &&
        AxisValue(pedal,1,32767)==0 && AxisValue(pedal,1,-32768)==1;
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
    if(SDL_JoystickGetDeviceType(index) == SDL_JOYSTICK_TYPE_WHEEL || !SDL_IsGameController(index))
        return true;
    const char *name = SDL_JoystickNameForIndex(index);
    const QString n = QString::fromUtf8(name ? name : "").toLower();
    return n.contains("rs50") || n.contains("racing wheel") || n.contains("pedal") ||
           n.contains("shifter") || n.contains("handbrake") || n.contains("simagic") ||
           n.contains("moza") || n.contains("fanatec") || n.contains("thrustmaster wheel");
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
RigInput::RigInput() : bindings(Load()), native(std::make_unique<NativeRigContext>()) { Refresh(true); Sample(); }
RigInput::~RigInput()
{
    for(const auto &d : devices) if(d.handle) SDL_JoystickClose(d.handle);
    devices.clear();
}
void RigInput::Refresh(bool force)
{
    if(!force && scan.isValid() && scan.elapsed() < 500) return;
    scan.restart();
    native->Refresh();
    for(auto it=devices.begin();it!=devices.end();) {
        if(it->native && !native->devices.contains(it.key())) {
            for(int i=0;i<BindingCount;++i) if(bindings[i].device==it->key) armed[i]=false;
            it=devices.erase(it);
        } else ++it;
    }
    for(auto it=native->devices.cbegin();it!=native->devices.cend();++it) {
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
    native->api->Sample();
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
double RigInput::AxisValue(const Binding &b,int row,int raw)
{
    if(!AxisValid(b,row)) return 0;
    double value;
    if(row==0) {
        const bool right = (raw-b.rest)*(double)(b.positive-b.rest)>=0;
        value = (raw-b.rest)/(double)((right?b.positive:b.negative)-b.rest);
        value = std::clamp(value,0.0,1.0);
        value = std::max(0.0,(value-0.015)/0.985);
        return right?value:-value;
    }
    value = std::clamp((raw-b.rest)/(double)(b.positive-b.rest),0.0,1.0);
    return std::max(0.0,(value-0.02)/0.98);
}
bool RigInput::Poll(bool active)
{
    Refresh();
    Sample();
    int steer=0, gas=0, stop=0;
    uint32_t pressed=0;
    for(int i=0;i<BindingCount;++i) {
        const auto &b=bindings[i];
        auto *joy=active?Find(b.device):nullptr;
        if(!joy || b.channel<0) { armed[i]=false; continue; }
        if(i<AxisCount) {
            if(b.channel>=joy->Axes() || !AxisValid(b,i)) {armed[i]=false;continue;}
            const auto v=AxisValue(b,i,joy->Axis(b.channel));
            if(!armed[i]) {
                if(std::abs(v)<=0.05) armed[i]=true;
                else continue;
            }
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
    const bool changed=steering!=steer || throttle!=gas || brake!=stop || buttons!=pressed;
    steering=steer; throttle=gas; brake=stop; buttons=pressed;
    return changed;
}
void RigInput::Merge(ChiakiControllerState &state) const
{
    if(std::abs(steering)>std::abs((int)state.left_x)) state.left_x=static_cast<int16_t>(steering);
    state.r2_state=static_cast<uint8_t>(std::max(throttle,(int)state.r2_state));
    state.l2_state=static_cast<uint8_t>(std::max(brake,(int)state.l2_state));
    state.buttons|=buttons;
}
void RigInput::Configure()
{
    ControllerManager::GetInstance();
    RigInput reader;
    auto values=Load();
    QDialog dlg;
    dlg.setWindowTitle("Chiaki Rig - Wheel and pedals");
    dlg.resize(1020,780);
    auto *outer=new QVBoxLayout(&dlg);
    auto *enabled=new QCheckBox("Enable wheel and pedal input");
    enabled->setChecked(Enabled());
    outer->addWidget(enabled);
    auto *instructions=new QLabel("Choose the device and axis, then use Driver range for steering (centered) or a released pedal. Alternatively click Learn and move the control once in either direction. Live raw values and observed min/max below distinguish a frozen input from a rejected assignment. Invert reverses steering. Configure before streaming.");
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
        if(!reader.native->api->initialized) summary.prepend("Classic SDL2: "+reader.native->api->error);
        monitor->setText(summary.isEmpty()?"No raw racing devices detected. Check USB connection and PC mode.":summary.join("\n"));
        for(int i=0;i<BindingCount;++i) {
            const auto &b=values[i];
            auto *joy=reader.Find(b.device);
            QString msg="Not assigned";
            if(!b.device.isEmpty()) {
                if(!joy) msg="Offline / ambiguous";
                else if(i<AxisCount && b.channel<joy->Axes()) {
                    const int raw=joy->Axis(b.channel);
                    msg=QString("%1 | %2").arg(raw).arg(AxisValid(b,i)?
                        QString::number(std::lround(AxisValue(b,i,raw)*100))+"%":"Learn once");
                } else if(i>=AxisCount && b.channel<joy->Buttons())
                    msg=joy->Button(b.channel)?"Pressed":"Released";
                else msg="Invalid index";
            }
            rows[i].live->setText(msg);
        }
    });
    timer.start(20);
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel);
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
        QMetaObject::invokeMethod(ControllerManager::GetInstance(),"UpdateAvailableControllers",Qt::DirectConnection);
    }
}
#endif
