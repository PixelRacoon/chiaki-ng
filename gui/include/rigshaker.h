// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#pragma once
#include <QtGlobal>
#if defined(Q_OS_WIN) && defined(CHIAKI_GUI_ENABLE_SDL_GAMECONTROLLER)
#include <SDL.h>
#include <QString>
#include <QElapsedTimer>
#include "righapticsignal.h"
#include "rigshakercore.h"
class QWidget;
class RigShaker {
public:
    RigShaker();
    ~RigShaker();
    static bool Enabled();
    static bool SelfTest();
    static void Configure(QWidget *parent);
    void Update(const std::vector<uint8_t> &pcm,const RigHapticSignal::RawStatus &raw,bool active);
    QString Diagnostics() const;
private:
    struct Config {
        QString device;
        bool enabled=false,classic=true;
        RigShakerConfig dsp;
    };
    static Config Load();
    static void Save(const Config &c);
    explicit RigShaker(const Config &c);
    bool Open();
    void Close();
    bool Queue(const std::vector<int16_t> &samples);
    Config config;
    RigShakerCore core;
    bool audioInit=false,fault=false;
    SDL_AudioDeviceID audio=0;
    QElapsedTimer clock;
    qint64 lastNs=0;
    double remainder=0;
    quint64 frames=0,pcmPackets=0,overruns=0;
    double peak=0;
    QString status="Waiting for focused PS5 stream",source="none";
};
#endif
