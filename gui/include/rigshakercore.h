// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

// Standalone DSP; input PS5 S16LE stereo 3000 Hz, output S16 stereo 48000 Hz.
// Filter at the native sample rate, interpolate each sample 16x to keep delay bounded.
struct RigShakerConfig {
    int mode=1; // 0 original filtered PCM, 1 amplitude-controlled bass carrier
    int routing=0; // 0 mono both, 1 stereo, 2 left only, 3 right only
    double low=15,high=100,carrier=45,gain=4,limit=15;
};
class RigShakerCore {
    static constexpr double Pi=3.14159265358979323846;
    struct Filter {
        double b0=1,b1=0,b2=0,a1=0,a2=0,z1=0,z2=0;
        void Set(double hz,bool highpass) {
            const double w=2*Pi*hz/3000.0, cs=std::cos(w),alpha=std::sin(w)/std::sqrt(2.0);
            const double a0=1+alpha;
            b0=(highpass?(1+cs):(1-cs))/(2*a0);
            b1=(highpass?-(1+cs):(1-cs))/a0;b2=b0;
            a1=-2*cs/a0;a2=(1-alpha)/a0;z1=z2=0;
        }
        double Step(double x){
            const double y=b0*x+z1;z1=b1*x-a1*y+z2;z2=b2*x-a2*y;return y;
        }
    };
    RigShakerConfig c;
    std::array<Filter,2> hp{},lp{};
    std::array<double,2> previous{};
    double phase=0,envelope=0,limiter=0;
    static double Decode(const uint8_t *p){
        const unsigned u=unsigned(p[0])|(unsigned(p[1])<<8);
        return (u>=32768?int(u)-65536:int(u))/32768.0;
    }
    void Emit(std::vector<int16_t> &out,std::array<double,2> x) {
        const double cap=std::clamp(c.limit,0.0,50.0)/100.0;
        for(auto &v:x)v*=cap;
        if(c.routing==0){const double mono=(x[0]+x[1])/2;x={mono,mono};}
        else if(c.routing==2)x[1]=0;
        else if(c.routing==3)x[0]=0;
        for(int i=1;i<=16;++i){
            for(int ch=0;ch<2;++ch){
                const double y=previous[ch]+(x[ch]-previous[ch])*i/16.0;
                out.push_back(int16_t(std::lround(std::clamp(y,-cap,cap)*32767)));
            }
        }
        previous=x;
    }
    void Sample(std::vector<int16_t> &out,double l,double r){
        std::array<double,2> x{lp[0].Step(hp[0].Step(l))*c.gain,lp[1].Step(hp[1].Step(r))*c.gain};
        // Linked peak limiter with immediate attack, slow release. Reduce gain
        // rather than flattening every peak into a rectangular waveform.
        const double peak=(std::max)(std::abs(x[0]),std::abs(x[1]));
        limiter=(std::max)(peak,limiter*0.999);
        const double divisor=(std::max)(1.0,limiter);
        Emit(out,{x[0]/divisor,x[1]/divisor});
    }
public:
    explicit RigShakerCore(RigShakerConfig config={}):c(config){Reset();}
    void Reset(){
        previous={};phase=envelope=limiter=0;
        for(int ch=0;ch<2;++ch){hp[ch].Set(c.low,true);lp[ch].Set(c.high,false);}
    }
    std::vector<int16_t> Waveform(const std::vector<uint8_t> &pcm){
        std::vector<int16_t> out;
        const size_t frames=(std::min)(pcm.size()/4,size_t(120));
        out.reserve(frames*32);
        for(size_t i=0;i<frames;++i)Sample(out,Decode(pcm.data()+4*i),Decode(pcm.data()+4*i+2));
        return out;
    }
    std::vector<int16_t> Carrier(size_t frames,double intensity,double frequency){
        frames=(std::min)(frames,size_t(120));
        std::vector<int16_t> out;out.reserve(frames*32);
        // Apply gain to the envelope BEFORE modulation, not to the sine.
        // A strong effect cannot create clipping harmonics or move the carrier.
        const double target=std::clamp(intensity*c.gain,0.0,1.0);
        const double hz=std::clamp(frequency,c.low,c.high);
        const double step=2*Pi*hz/3000.0;
        for(size_t i=0;i<frames;++i){
            // Short attack and longer decay keep transitions click-free.
            envelope+=(target-envelope)*(target>envelope?0.035:0.007);
            const double y=std::sin(phase)*envelope;
            phase=std::fmod(phase+step,2*Pi);
            Emit(out,{y,y});
        }
        return out;
    }
    static bool SelfTest(){
        RigShakerConfig cfg;cfg.limit=15;cfg.gain=4;cfg.routing=1;
        RigShakerCore dsp(cfg);
        auto silent=dsp.Carrier(120,0,45);
        if(silent.size()!=3840 || std::any_of(silent.begin(),silent.end(),[](int16_t x){return x!=0;}))return false;
        int max=0,min=0;
        for(int i=0;i<10;++i){
            auto a=dsp.Carrier(120,1,45);
            for(auto v:a){max=(std::max)(max,int(v));min=(std::min)(min,int(v));}
        }
        if(max<1000 || min>-1000 || max>4916 || min<-4916)return false;
        dsp.Reset();std::vector<uint8_t> pcm(480);
        for(int i=0;i<120;++i){
            const int16_t v=int16_t(std::lround(12000*std::sin(2*Pi*45*i/3000.0)));
            pcm[4*i]=uint8_t(uint16_t(v)&255);pcm[4*i+1]=uint8_t(uint16_t(v)>>8);
        }
        auto wave=dsp.Waveform(pcm);bool left=false;
        for(size_t i=0;i<wave.size();i+=2){left|=wave[i]!=0;if(wave[i+1]!=0)return false;}
        if(!left)return false;
        // At maximum gain and full input, a steady carrier remains a sine,
        // with no flat-top clipping or third harmonic above the chosen band.
        cfg.low=27;cfg.high=35;cfg.carrier=34;cfg.gain=30;cfg.limit=50;
        RigShakerCore clean(cfg);
        for(int j=0;j<20;++j)clean.Carrier(120,1,34);
        double fundamental=0,third=0,cos1=0,cos3=0;int n=0;
        for(int j=0;j<25;++j){auto a=clean.Carrier(120,1,34);for(size_t i=0;i<a.size();i+=32){double y=a[i]/32767.0;double angle=2*Pi*34*n++/3000.0;fundamental+=y*std::sin(angle);cos1+=y*std::cos(angle);third+=y*std::sin(3*angle);cos3+=y*std::cos(3*angle);}}
        if(std::hypot(fundamental,cos1)<100 || std::hypot(third,cos3)>std::hypot(fundamental,cos1)*0.01)return false;
        cfg.routing=0;RigShakerCore mono(cfg);auto both=mono.Waveform(pcm);
        for(size_t i=0;i<both.size();i+=2)if(both[i]!=both[i+1])return false;
        return true;
    }
};
