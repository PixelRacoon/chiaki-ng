// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#pragma once
#include <QtGlobal>
#if defined(Q_OS_WIN) && defined(CHIAKI_GUI_ENABLE_SDL_GAMECONTROLLER)
#include <chiaki/controller.h>
#include <SDL.h>
#include <QElapsedTimer>
#include <QMap>
#include <QString>
#include <array>

class RigInput
{
public:
    RigInput();
    ~RigInput();
    RigInput(const RigInput &) = delete;
    RigInput &operator=(const RigInput &) = delete;
    static bool Enabled();
    static bool IsReservedDevice(int index);
    static void Configure();
    bool Poll(bool active);
    void Merge(ChiakiControllerState &state) const;
private:
    static constexpr int AxisCount = 4;
    static constexpr int BindingCount = AxisCount + 16;
    struct Binding {
        QString device;
        int channel = 0, rest = 0, negative = 0, positive = 0, captures = 0;
    };
    struct Device {
        QString key, name;
        SDL_Joystick *handle = nullptr;
    };
    using Bindings = std::array<Binding, BindingCount>;
    static Bindings Load();
    static void Save(const Bindings &bindings, bool enabled);
    static bool Candidate(int index);
    static QString DeviceKey(int index);
    void Refresh(bool force = false);
    SDL_Joystick *Find(const QString &key) const;
    static bool AxisValid(const Binding &b, int row);
    static double AxisValue(const Binding &b, int row, int raw);
    Bindings bindings;
    std::array<bool, BindingCount> armed{};
    QMap<SDL_JoystickID, Device> devices;
    QElapsedTimer scan;
    int steering = 0, throttle = 0, brake = 0;
    uint32_t buttons = 0;
};
#endif
