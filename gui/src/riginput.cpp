// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#include "riginput.h"
#if defined(Q_OS_WIN) && defined(CHIAKI_GUI_ENABLE_SDL_GAMECONTROLLER)
#include "controllermanager.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <QMessageBox>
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


struct NativeRigDevice {
    IDirectInputDevice8W *device = nullptr;
    QString name, key;
    DIJOYSTATE2 state{};
    int buttonCount = 0;
    bool valid = false;
    HRESULT result = E_FAIL;
    ~NativeRigDevice() { if(device) { device->Unacquire(); device->Release(); } }
    void Sample() {
        valid = false;
        if(!device) return;
        result = device->Poll();
        if(FAILED(result)) {
            result = device->Acquire();
            if(FAILED(result)) return;
            device->Poll();
        }
        result = device->GetDeviceState(sizeof(state), &state);
        if(result == DIERR_INPUTLOST || result == DIERR_NOTACQUIRED) {
            result = device->Acquire();
            if(SUCCEEDED(result)) {
                device->Poll();
                result = device->GetDeviceState(sizeof(state), &state);
            }
        }
        valid = SUCCEEDED(result);
    }
    int Axis(int i) const {
        const LONG a[] = {state.lX,state.lY,state.lZ,state.lRx,state.lRy,state.lRz,state.rglSlider[0],state.rglSlider[1]};
        return valid && i>=0 && i<8 ? static_cast<int>(a[i]) : 0;
    }
};

struct NativeRigContext {
    IDirectInput8W *api = nullptr;
    HWND window = nullptr;
    QMap<QString,std::shared_ptr<NativeRigDevice>> devices;
    QSet<QString> seen;
    HRESULT result = E_FAIL;
    NativeRigContext() {
        const auto module = GetModuleHandleW(nullptr);
        window = CreateWindowExW(0,L"STATIC",L"Chiaki Rig Input",WS_POPUP,0,0,1,1,nullptr,nullptr,module,nullptr);
        result = DirectInput8Create(module,DIRECTINPUT_VERSION,IID_IDirectInput8W,reinterpret_cast<void **>(&api),nullptr);
    }
    ~NativeRigContext() {
        devices.clear();
        if(api) api->Release();
        if(window) DestroyWindow(window);
    }
    static BOOL CALLBACK OnDevice(const DIDEVICEINSTANCEW *instance, void *arg) {
        auto &ctx = *static_cast<NativeRigContext *>(arg);
        const QString name = QString::fromWCharArray(instance->tszProductName);
        const QString lower = name.toLower();
        // Leave ordinary gamepads to Chiaki's existing SDL path.
        if(lower.contains("dualsense") || lower.contains("dualshock") || lower.contains("wireless controller") ||
           lower.contains("xbox") || lower.contains("xinput") || lower.contains("gamepad") ||
           lower.contains("game pad")) return DIENUM_CONTINUE;
        const GUID &g=instance->guidInstance;
        const QString key = QString("DI:%1-%2-%3-%4|%5")
            .arg(g.Data1,8,16,QChar('0')).arg(g.Data2,4,16,QChar('0')).arg(g.Data3,4,16,QChar('0'))
            .arg(QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(g.Data4),8).toHex())).arg(name);
        ctx.seen.insert(key);
        if(ctx.devices.contains(key)) return DIENUM_CONTINUE;
        auto d = std::make_shared<NativeRigDevice>();
        d->key=key; d->name=name;
        d->result=ctx.api->CreateDevice(g,&d->device,nullptr);
        if(SUCCEEDED(d->result))
            d->result=d->device->SetDataFormat(&c_dfDIJoystick2);
        if(SUCCEEDED(d->result))
            d->result=d->device->SetCooperativeLevel(ctx.window,DISCL_BACKGROUND|DISCL_NONEXCLUSIVE);
        if(SUCCEEDED(d->result)) {
            DIDEVCAPS caps{};
            caps.dwSize=sizeof(caps);
            if(SUCCEEDED(d->device->GetCapabilities(&caps))) d->buttonCount=static_cast<int>(std::min<DWORD>(128,caps.dwButtons));
            d->result=d->device->Acquire();
            ctx.devices.insert(key,d);
        }
        return DIENUM_CONTINUE;
    }
    void Refresh() {
        if(!api || !window) return;
        seen.clear();
        result=api->EnumDevices(DI8DEVCLASS_GAMECTRL,OnDevice,this,DIEDFL_ATTACHEDONLY);
        if(FAILED(result)) return;
        for(auto it=devices.begin();it!=devices.end();) {
            if(!seen.contains(it.key())) { it.value()->valid=false; it=devices.erase(it); }
            else ++it;
        }
    }
};
bool RigInput::Device::Attached() const {
    return native ? native->valid : handle && SDL_JoystickGetAttached(handle);
}
int RigInput::Device::Axes() const { return native?8:SDL_JoystickNumAxes(handle); }
int RigInput::Device::Buttons() const { return native?native->buttonCount:SDL_JoystickNumButtons(handle); }
int RigInput::Device::Axis(int i) const { return native?native->Axis(i):SDL_JoystickGetAxis(handle,i); }
bool RigInput::Device::Button(int i) const {
    return native ? native->valid && i>=0 && i<native->buttonCount && (native->state.rgbButtons[i]&0x80) : SDL_JoystickGetButton(handle,i)!=0;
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
        return b.device == key || (b.device.startsWith("DI:") && b.device.section('|',1).compare(key.section('|',1),Qt::CaseInsensitive)==0);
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
        if(it->native && !native->devices.contains(it->key)) {
            for(int i=0;i<BindingCount;++i) if(bindings[i].device==it->key) armed[i]=false;
            it=devices.erase(it);
        } else ++it;
    }
    for(auto it=native->devices.cbegin();it!=native->devices.cend();++it) {
        if(!devices.contains(it.key())) devices.insert(it.key(),Device{it.key(),it.value()->name+" [DirectInput]",nullptr,it.value()});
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
    for(auto &d:devices) if(d.native) d.native->Sample();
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
    dlg.resize(1150,780);
    auto *outer=new QVBoxLayout(&dlg);
    auto *enabled=new QCheckBox("Enable wheel and pedal input");
    enabled->setChecked(Enabled());
    outer->addWidget(enabled);
    auto *instructions=new QLabel("Select the [DirectInput] device first (or [SDL] if it works). Use Learn, move only the desired axis or press the desired button, then capture the calibration positions. For steering: center, left, right. For pedals: released and fully pressed. Release controls before connecting. USB devices with identical IDs are not used until only one is connected. Configure before starting a stream.");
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
    std::array<Row,BindingCount> rows{};
    int learning=-1;
    std::array<int,128> baseline{};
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
            const int count=i<AxisCount?joy->Axes():joy->Buttons();
            for(int n=0;n<std::min(count,128);++n)
                baseline[n]=i<AxisCount?joy->Axis(n):joy->Button(n);
            learning=i; learnTime.restart(); rows[i].learn->setText("Move / press...");
        });
        if(i<AxisCount) {
            auto capture=[&,i](int which) {
                auto &b=values[i];
                auto *joy=reader.Find(b.device);
                if(!joy || b.channel>=joy->Axes()) return;
                reader.Sample();
                if(!joy->Attached()) return;
                const int raw=joy->Axis(b.channel);
                if(which==1) b.rest=raw;
                if(which==2) b.negative=raw;
                if(which==4) b.positive=raw;
                b.captures|=which;
            };
            auto *rest=new QPushButton(i==0?"Center":"Released");
            auto *positive=new QPushButton(i==0?"Right":"Full");
            grid->addWidget(rest,i,5);
            grid->addWidget(positive,i,7);
            QObject::connect(rest,&QPushButton::clicked,&dlg,[capture]{capture(1);});
            QObject::connect(positive,&QPushButton::clicked,&dlg,[capture]{capture(4);});
            if(i==0) {
                auto *negative=new QPushButton("Left");
                grid->addWidget(negative,i,6);
                QObject::connect(negative,&QPushButton::clicked,&dlg,[capture]{capture(2);});
            }
        }
    }
    fillDevices();
    QObject::connect(refresh,&QPushButton::clicked,&dlg,[&]{stopLearning();fillDevices();});
    QTimer timer;
    QObject::connect(&timer,&QTimer::timeout,&dlg,[&]{
        reader.Refresh();
        reader.Sample();
        if(learning>=0) {
            auto *joy=reader.Find(values[learning].device);
            if(!joy || learnTime.elapsed()>12000) stopLearning();
            else {
                const int count=learning<AxisCount?joy->Axes():joy->Buttons();
                int best=-1, magnitude=learning<AxisCount?5000:0;
                for(int n=0;n<std::min(count,128);++n) {
                    const int delta=learning<AxisCount?std::abs(joy->Axis(n)-baseline[n]):
                        (joy->Button(n) && !baseline[n]?1:0);
                    if(delta>magnitude) {magnitude=delta;best=n;}
                }
                if(best>=0) {rows[learning].channel->setValue(best);values[learning].captures=0;stopLearning();}
            }
        }
        QStringList summary;
        for(const auto &d:reader.devices) {
            if(!d.Attached()) {
                if(d.native) summary<<d.name+QString(" | read failed 0x%1").arg(static_cast<quint32>(d.native->result),8,16,QChar('0'));
                continue;
            }
            QStringList axes, held;
            for(int a=0;a<std::min(16,d.Axes());++a)
                axes<<QString("%1:%2").arg(a).arg(d.Axis(a));
            for(int b=0;b<std::min(128,d.Buttons());++b)
                if(d.Button(b)) held<<QString::number(b);
            summary<<d.name+" | axes "+axes.join(" ")+" | pressed "+held.join(",");
        }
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
                        QString::number(std::lround(AxisValue(b,i,raw)*100))+"%":"Calibrate");
                } else if(i>=AxisCount && b.channel<joy->Buttons())
                    msg=joy->Button(b.channel)?"Pressed":"Released";
                else msg="Invalid index";
            }
            rows[i].live->setText(msg);
        }
    });
    timer.start(50);
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel);
    outer->addWidget(buttons);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dlg,[&]{
        if(enabled->isChecked()) {
            QStringList invalid;
            for(int i=0;i<AxisCount;++i) {
                if(i==3 && values[i].device.isEmpty()) continue;
                auto *joy=reader.Find(values[i].device);
                if(!joy || values[i].channel>=joy->Axes() || !AxisValid(values[i],i))
                    invalid<<QString::fromLatin1(names[i]);
            }
            if(!invalid.isEmpty()) {
                QMessageBox::warning(&dlg,"Calibration required","These inputs must be connected and calibrated before enabling the rig:\n"+invalid.join("\n"));
                return;
            }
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
