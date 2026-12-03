// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

// Original PS5 haptics: signed little-endian 16-bit stereo at 3000 Hz.
// Only a bounded, recent window is used; no delayed replay of network data.
class RigHapticSignal {
public:
    using Clock=std::chrono::steady_clock;
    struct Reading {
        double left=0, right=0, hz=40;
        bool fresh=false;
        uint64_t frames=0;
    };
    void Push(const uint8_t *data,size_t bytes) {
        if(!data || !bytes || bytes%4)return;
        const auto now=Clock::now();
        std::lock_guard<std::mutex> lock(mutex);
        if(now-last>std::chrono::milliseconds(80)) count=cursor=pendingBytes=0;
        last=now; ++frames;pcmBytes+=bytes;
        // Latch the energy of short packets before the next packet can overwrite it.
        double packetAmplitude=0;
        for(int ch=0;ch<2;++ch){
            double sq=0;const size_t n=bytes/4;
            for(size_t i=ch*2;i<bytes;i+=4){unsigned u=unsigned(data[i])|(unsigned(data[i+1])<<8);double v=(u>=32768?int(u)-65536:int(u))/32768.0;sq+=v*v;}
            // Mean-square amplitude also retains low-frequency partial waves.
            packetAmplitude=(std::max)(packetAmplitude,std::sqrt(sq/n));
        }
        if(packetAmplitude>0.0001)++nonzeroPcm;
        if(now-pcmHoldAt>std::chrono::milliseconds(100) || packetAmplitude>=pcmHold){pcmHold=packetAmplitude;pcmHoldAt=now;}
        // Independent, bounded FIFO for an optional waveform consumer.
        // Never block the audio producer on the receiver or replay stale data.
        const size_t copyBytes=(std::min)(bytes,pending.size());
        const size_t keep=(std::min)(pendingBytes,pending.size()-copyBytes);
        if(keep)std::move(pending.begin()+pendingBytes-keep,pending.begin()+pendingBytes,pending.begin());
        std::copy_n(data+bytes-copyBytes,copyBytes,pending.begin()+keep);
        pendingBytes=keep+copyBytes;
        // A maximum of 40 ms of the most recent stereo samples.
        size_t start=bytes>Capacity*4?bytes-Capacity*4:0;
        for(size_t i=start;i<bytes;i+=4) {
            for(int ch=0;ch<2;++ch) {
                unsigned v=unsigned(data[i+ch*2])|(unsigned(data[i+ch*2+1])<<8);
                samples[ch][cursor]=v>=32768?int(v)-65536:int(v);
                peakPcm=(std::max)(peakPcm,std::abs(samples[ch][cursor]/32768.0));
            }
            cursor=(cursor+1)%Capacity;
            count=(std::min)(Capacity,count+1);
        }
    }
    std::vector<uint8_t> TakePcm() {
        std::lock_guard<std::mutex> lock(mutex);
        if(Clock::now()-last>std::chrono::milliseconds(80))pendingBytes=0;
        std::vector<uint8_t> out(pending.begin(),pending.begin()+pendingBytes);
        pendingBytes=0;
        return out;
    }
    struct RawStatus {
        uint64_t pcmPackets=0,rumbleEvents=0,pcmBytes=0,nonzeroPcm=0,nonzeroRumble=0;
        bool pcmFresh=false,rumbleFresh=false;
        double pcmRms=0,rumbleLevel=0,peakPcm=0,peakRumble=0;
        uint8_t left=0,right=0;
    };
    void PushRumble(uint8_t l,uint8_t r) {
        std::lock_guard<std::mutex> lock(mutex);
        rumbleLeft=l;rumbleRight=r;rumbleLast=Clock::now();++rumbleEvents;
        const double amplitude=(std::max)(l,r)/255.0;
        if(l || r)++nonzeroRumble;
        if(rumbleLast-rumbleHoldAt>std::chrono::milliseconds(120) || amplitude>=rumbleHold){rumbleHold=amplitude;rumbleHoldAt=rumbleLast;}
        peakRumble=(std::max)(peakRumble,(std::max)(l,r)/255.0);
    }
    RawStatus Snapshot() {
        std::lock_guard<std::mutex> lock(mutex);
        RawStatus out;out.pcmPackets=frames;out.rumbleEvents=rumbleEvents;out.pcmBytes=pcmBytes;out.nonzeroPcm=nonzeroPcm;out.nonzeroRumble=nonzeroRumble;
        const auto now=Clock::now();
        out.pcmFresh=count && now-last<=std::chrono::milliseconds(100);
        out.rumbleFresh=rumbleEvents && now-rumbleLast<=std::chrono::milliseconds(500);
        out.left=rumbleLeft;out.right=rumbleRight;
        if(out.rumbleFresh)out.rumbleLevel=(std::max)(rumbleLeft,rumbleRight)/255.0;
        if(out.pcmFresh){
            for(int ch=0;ch<2;++ch){
                double sum=0,squares=0;
                for(size_t i=0;i<count;++i){double x=samples[ch][(cursor+Capacity-count+i)%Capacity]/32768.0;sum+=x;squares+=x*x;}
                out.pcmRms=(std::max)(out.pcmRms,std::sqrt((std::max)(0.0,squares/count-(sum/count)*(sum/count))));
            }
        }
        if(now-pcmHoldAt<=std::chrono::milliseconds(100) && pcmHold>0){out.pcmFresh=true;out.pcmRms=(std::max)(out.pcmRms,pcmHold);}
        if(now-rumbleHoldAt<=std::chrono::milliseconds(120) && rumbleHold>0){out.rumbleFresh=true;out.rumbleLevel=(std::max)(out.rumbleLevel,rumbleHold);}
        out.peakPcm=peakPcm;out.peakRumble=peakRumble;
        return out;
    }
    Reading Read() {
        std::lock_guard<std::mutex> lock(mutex);
        Reading r; r.frames=frames;
        if(!count || Clock::now()-last>std::chrono::milliseconds(80))return r;
        r.fresh=true;
        std::array<double,Capacity> mono[2]{};
        double energy[2]{};
        for(int ch=0;ch<2;++ch) {
            double mean=0;
            for(size_t i=0;i<count;++i) {
                mono[ch][i]=samples[ch][(cursor+Capacity-count+i)%Capacity]/32768.0;
                mean+=mono[ch][i];
            }
            mean/=count;
            for(size_t i=0;i<count;++i) {
                mono[ch][i]-=mean;
                energy[ch]+=mono[ch][i]*mono[ch][i];
            }
        }
        r.left=std::sqrt(energy[0]/count);r.right=std::sqrt(energy[1]/count);
        const auto &wave=mono[energy[1]>energy[0]?1:0];
        // Periodic FFB is an approximation of the dominant vibration,
        // not an arbitrary-waveform or TRUEFORCE transport.
        if(count>=60 && (std::max)(r.left,r.right)>0.0005) {
            int bestLag=0;double best=0.25;
            for(int lag=30;lag<=100 && size_t(lag+20)<=count;++lag) {
                double xy=0,xx=0,yy=0;
                for(size_t i=size_t(lag);i<count;++i) {
                    const double a=wave[i],b=wave[i-lag];
                    xy+=a*b;xx+=a*a;yy+=b*b;
                }
                const double corr=(xx>0 && yy>0)?xy/std::sqrt(xx*yy):0;
                if(corr>best+0.015) {best=corr;bestLag=lag;}
            }
            if(bestLag)r.hz=std::clamp(3000.0/bestLag,30.0,80.0);
        }
        return r;
    }
    struct Band {
        bool fresh=false;
        double peakHz=0, rms=0, fraction=0, totalRms=0;
    };
    Band AnalyzeBand(double low,double high) {
        std::array<double,Capacity> x[2]{};
        size_t n=0;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if(count<60 || Clock::now()-last>std::chrono::milliseconds(100))return {};
            n=count;
            for(int c=0;c<2;++c)for(size_t i=0;i<n;++i)x[c][i]=samples[c][(cursor+Capacity-n+i)%Capacity]/32768.0;
        }
        Band b;b.fresh=true;
        double power[2]{},peak=0,bandPower=0,total=0;
        for(int c=0;c<2;++c) {
            double mean=0;for(size_t i=0;i<n;++i)mean+=x[c][i];mean/=n;
            for(size_t i=0;i<n;++i) {x[c][i]-=mean;power[c]+=x[c][i]*x[c][i];}
        }
        b.totalRms=std::sqrt((std::max)(power[0],power[1])/n);
        constexpr double pi=3.14159265358979323846;
        // 40ms window = 25 Hz native bin spacing. Stereo energy is preserved,
        // never sum opposite-polarity samples before spectral analysis.
        for(int k=1;k<=int(n/2);++k) {
            const double hz=3000.0*k/n;
            double e=0;
            for(int c=0;c<2;++c) {
                double re=0,im=0;
                for(size_t i=0;i<n;++i) {
                    const double v=x[c][i]*(0.5-0.5*std::cos(2*pi*i/(n-1)));
                    const double phase=2*pi*k*i/n;
                    re+=v*std::cos(phase);im+=v*std::sin(phase);
                }
                e+=re*re+im*im;
            }
            total+=e;
            if(hz>=low && hz<=high)bandPower+=e;
            if(e>peak){peak=e;b.peakHz=hz;}
        }
        if(total>1e-12) {
            b.fraction=std::clamp(bandPower/total,0.0,1.0);
            b.rms=b.totalRms*std::sqrt(b.fraction);
        }
        return b;
    }
    void Clear() {
        std::lock_guard<std::mutex> lock(mutex);
        cursor=count=pendingBytes=0;last=rumbleLast=Clock::time_point{};
        rumbleLeft=rumbleRight=0;peakPcm=peakRumble=pcmHold=rumbleHold=0;frames=rumbleEvents=pcmBytes=nonzeroPcm=nonzeroRumble=0;pcmHoldAt=rumbleHoldAt=Clock::time_point{};
    }
    static double Strength(const Reading &r,int limit,int boost) {
        if(!r.fresh)return 0;
        double rms=(std::max)(r.left,r.right);
        if(rms<0.0005)return 0;
        return std::clamp(rms*std::clamp(boost,1,20),0.0,1.0)*std::clamp(limit,0,10)/100.0;
    }
    static bool SelfTest() {
        RigHapticSignal signal;
        std::array<uint8_t,480> b{};
        for(int i=0;i<120;++i) {
            int16_t v=static_cast<int16_t>(std::lround(12000*std::sin(6.283185307179586*50*i/3000)));
            uint16_t u=static_cast<uint16_t>(v);
            b[4*i]=uint8_t(u); b[4*i+1]=uint8_t(u>>8);
            // opposite polarity confirms separate stereo analysis
            u=static_cast<uint16_t>(-v);b[4*i+2]=uint8_t(u);b[4*i+3]=uint8_t(u>>8);
        }
        signal.Push(b.data(),b.size());
        const auto pcm=signal.TakePcm();
        if(pcm.size()!=b.size() || !std::equal(pcm.begin(),pcm.end(),b.begin()) || !signal.TakePcm().empty())return false;
        const auto r=signal.Read();
        if(!r.fresh || r.frames!=1 || r.left<0.24 || r.left>0.28 ||
           std::abs(r.left-r.right)>0.001 || std::abs(r.hz-50)>5 ||
           Strength(r,100,100)>0.100001 || Strength(r,3,4)<=0)return false;
        const auto band=signal.AnalyzeBand(25,75);
        const auto outside=signal.AnalyzeBand(200,350);
        if(!band.fresh || band.peakHz!=50 || band.fraction<0.8 || outside.fraction>0.05)return false;
        signal.PushRumble(64,128);const auto raw=signal.Snapshot();
        if(!raw.rumbleFresh || raw.rumbleEvents!=1 || raw.rumbleLevel<0.49 || raw.pcmPackets!=1)return false;
        signal.PushRumble(0,0);
        if(signal.Snapshot().rumbleLevel<0.49)return false; // short pulse survives a stop packet
        signal.Clear();
        if(signal.Snapshot().rumbleLevel!=0 || signal.Snapshot().pcmRms!=0)return false;
        return Strength(signal.Read(),10,20)==0 && !signal.AnalyzeBand(25,75).fresh;
    }
private:
    static constexpr size_t Capacity=120;
    std::mutex mutex;
    std::array<int,Capacity> samples[2]{};
    std::array<uint8_t,480> pending{};
    size_t pendingBytes=0;
    size_t cursor=0,count=0;
    uint64_t frames=0,rumbleEvents=0,pcmBytes=0,nonzeroPcm=0,nonzeroRumble=0;
    uint8_t rumbleLeft=0,rumbleRight=0;
    double peakPcm=0,peakRumble=0,pcmHold=0,rumbleHold=0;
    Clock::time_point last{},rumbleLast{},pcmHoldAt{},rumbleHoldAt{};
};
