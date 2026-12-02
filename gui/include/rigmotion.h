// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#pragma once
#include "rigmotioncore.h"
#include "righapticsignal.h"
#include <QString>
#include <QElapsedTimer>
#include <QFile>
#include <QUdpSocket>
#include <cstdint>
class QWidget;
class RigMotion {
public:
    RigMotion();
    ~RigMotion();
    static void Configure(QWidget *parent);
    static bool SelfTest();
    static void RegisterProfile();
    static bool Enabled();
    bool Toggle();
    bool IsArmed() const {return armed;}
    QString Status() const {return status;}
    QString Tick(bool active,double steer,double gas,double brake,RigHapticSignal &signal);
    void Stop();
private:
    struct Contract {quint32 game=0,signature=0;quint16 major=0,minor=0,port=0;int fields=0;QString path;};
    static Contract ReadContract(const QString &path);
    static QString ProfilePath();
    static bool RegisterLink(const QString &path);
    QByteArray Packet(const RigMotionValues &v,bool running);
    void Send(const RigMotionValues &v,bool running);
    RigMotionConfig config;
    Contract contract;
    RigMotionCore core;
    QUdpSocket socket;
    QFile csv;
    QElapsedTimer clock, tick, elapsed, spectralTick;
    RigHapticSignal::Band lastBand;
    quint64 emitter=0,session=0,counter=0;
    bool enabled=false,armed=false,logging=false,wasSending=false;
    QString status;
};
