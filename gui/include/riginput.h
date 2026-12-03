// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#pragma once
#include <QtGlobal>
#if defined(Q_OS_WIN) && defined(CHIAKI_GUI_ENABLE_SDL_GAMECONTROLLER)
#include <chiaki/controller.h>
#include <SDL.h>
#include <QElapsedTimer>
#include <QMap>
#include <QUdpSocket>
#include <QString>
#include <array>
#include <memory>
#include "righapticsignal.h"

class QWindow;
struct NativeRigDevice;
struct NativeRigContext;
struct RigDirectFeedback;
class RigMotion;
class RigShaker;

class RigInput
{
public:
    explicit RigInput(bool preview=false);
    ~RigInput();
    RigInput(const RigInput &) = delete;
    RigInput &operator=(const RigInput &) = delete;
    static bool Enabled();
    static bool TrueforceBridgeEnabled();
    static bool DirectFeedbackEnabled();
    static bool ShakerEnabled();
    static bool IsReservedDevice(int index);
    static void Configure(bool inStream=false,QWindow *parent=nullptr);
    static bool SelfTest();
    bool Poll(bool active);
    void Merge(ChiakiControllerState &state) const;
    QString UpdateFeedback(RigHapticSignal &signal, bool active);
    void StopFeedback();
    void StopShaker();
    QString ShakerDiagnostics() const;
    QString FeedbackDiagnostics() const;
    QString ToggleFeedbackTest();
    QString ToggleDirectFeedback();
    QString MotionDiagnostics() const;
    QString ToggleMotion(bool startOnly=false);
    QString InputStatus() const;
    QString UpdateMotion(bool active,RigHapticSignal &signal);
    void StopMotion();
private:
    static constexpr int AxisCount = 4;
    static constexpr int BindingCount = AxisCount + 16;
    struct Binding {
        QString device;
        int channel = 0, rest = 0, negative = 0, positive = 0, captures = 0;
        double gamma = 1.0, deadzone = -1.0, saturation = 100.0, minOutput = 0.0;
        int wheelRange = 900;
    };
    struct Device {
        QString key, name;
        SDL_Joystick *handle = nullptr;
        std::shared_ptr<NativeRigDevice> native;
        bool Attached() const;
        int Axes() const;
        int Buttons() const;
        int Axis(int index) const;
        bool Button(int index) const;
    };
    using Bindings = std::array<Binding, BindingCount>;
    static Bindings Load();
    static void Save(const Bindings &bindings, bool enabled);
    static bool Candidate(int index);
    static void MergeAxes(ChiakiControllerState &state,int steering,int throttle,int brake,uint32_t buttons);
    static QString DeviceKey(int index);
    void Refresh(bool force = false);
    Device *Find(const QString &key);
    Device *FindFeedbackWheel();
    int FeedbackAxis() const;
    static bool FeedbackCentered(Device *d,int axis,int range);
    void Sample();
    static bool AxisValid(const Binding &b, int row);
    static double RawAxisValue(const Binding &b, int row, int raw);
    static double CurveValue(const Binding &b, int row, double input);
    static double AxisValue(const Binding &b, int row, int raw);
    Bindings bindings;
    std::array<bool, BindingCount> armed{};
    QMap<QString, Device> devices;
    std::unique_ptr<NativeRigContext> native;
    QElapsedTimer scan;
    std::unique_ptr<RigMotion> motion;
    std::unique_ptr<RigShaker> shaker;
    unsigned motionReadyMask=0,motionUsedMask=0;
    bool inputEnabled=false,tfEnabled=false,tfSending=false,directEnabled=false;
    std::unique_ptr<RigDirectFeedback> direct;
    double directLimit=1;
    int directBoost=4,directHz=50,directAxis=0;
    QString directDevice;
    bool directArmWithMotion=false;
    QUdpSocket tfSocket;
    QElapsedTimer tfLast,tfAck,tfTest;
    int tfTestSamples=0;
    quint64 tfAudioBytes=0,tfTestPackets=0;
    quint64 tfPackets=0;
    bool tfAudioOpen=false;
    QString inputStatus;
    double motionSteer=0,motionGas=0,motionBrake=0;
    int steering = 0, throttle = 0, brake = 0;
    uint32_t buttons = 0;
};
#endif
