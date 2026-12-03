// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#pragma once
#include <algorithm>
#include <cmath>
#include <random>

// Pure, bounded synthetic cues. No speed/vehicle telemetry is invented.
struct RigMotionConfig {
    double gasPitch=2, brakePitch=-3, steerRoll=-3;
    double pitchSmooth=100, rollSmooth=150, heaveSmooth=90;
    double steerFullDegrees=90, gasReturnMs=1200, brakeReturnMs=2400;
    double gasFullPercent=100, brakeFullPercent=100, impactSmooth=20, heaveGain=12, rumbleHz=3;
    bool pedalWashout=true, allFrequencies=false, classicRumble=true, continuousRumble=true;
    double delay=5, ramp=5, roadMax=0.25, roadInterval=180;
    double lowHz=50, highHz=150, threshold=0.005, bandShare=15;
    double impactMax=0.6, cooldown=300, impactMs=240, heaveLimit=0.8;
    bool randomRoad=false, rumbleTrigger=false, heaveEnabled=true;
};
struct RigMotionValues {double pitch=0,roll=0,heave=0,road=0,impact=0,drive=0;};
class RigMotionCore {
    std::mt19937 rng{0x41c1};
    double elapsedGas=0, coast=0, roadAge=0, roadTarget=0, pulseAge=100, cooldownAge=100;
    bool above=false;
    double gasBaseline=0,brakeBaseline=0,impactFiltered=0,rumbleEnvelope=0,phase=0;
    RigMotionValues v;
    static double bound(double x,double lo,double hi){return std::isfinite(x)?std::clamp(x,lo,hi):0;}
    static double smooth(double old,double target,double ms,double dt) {
        return old+(target-old)*(1-std::exp(-dt/(std::max)(0.005,ms/1000)));
    }
public:
    void Reset(){elapsedGas=coast=roadAge=roadTarget=0;pulseAge=cooldownAge=100;above=false;gasBaseline=brakeBaseline=impactFiltered=rumbleEnvelope=phase=0;v={};}
    RigMotionValues Step(const RigMotionConfig &c,double steer,double gas,double brake,bool fresh,double bandRms,double share,double dt) {
        // Physical degrees from center, independent of game input curve.
        dt=bound(dt,0,0.08);steer=bound(steer/(std::max)(5.0,c.steerFullDegrees),-1,1);
        gas=bound(gas,0,1);brake=bound(brake,0,1);
        const double g=bound(gas*100/(std::max)(5.0,c.gasFullPercent),0,1);
        const double b=bound(brake*100/(std::max)(5.0,c.brakeFullPercent),0,1);
        if(g<gasBaseline)gasBaseline=g;
        if(b<brakeBaseline)brakeBaseline=b;
        const double gasCue=c.pedalWashout?(std::max)(0.0,g-gasBaseline):g;
        const double brakeCue=c.pedalWashout?(std::max)(0.0,b-brakeBaseline):b;
        gasBaseline=smooth(gasBaseline,g,c.gasReturnMs/3,dt);
        brakeBaseline=smooth(brakeBaseline,b,c.brakeReturnMs/3,dt);
        v.pitch=smooth(v.pitch,bound(gasCue*c.gasPitch+brakeCue*c.brakePitch,-5,5),c.pitchSmooth,dt);
        v.roll=smooth(v.roll,bound(steer*c.steerRoll,-5,5),c.rollSmooth,dt);
        // Time under throttle is only a driving proxy, not a speed estimate.
        if(brake>0.15){elapsedGas=coast=0;}
        else if(gas>0.08){elapsedGas=(std::min)(120.0,elapsedGas+dt);coast=2;}
        else {coast=(std::max)(0.0,coast-dt);if(coast<=0)elapsedGas=0;}
        v.drive=elapsedGas;
        const double scale=c.randomRoad && coast>0?bound((elapsedGas-c.delay)/(std::max)(0.1,c.ramp),0,1):0;
        if(scale>0) {
            roadAge+=dt;
            if(roadAge>=c.roadInterval/1000){roadAge=0;roadTarget=std::uniform_real_distribution<double>(-1,1)(rng);}
        } else {roadAge=0;roadTarget=0;}
        v.road=smooth(v.road,roadTarget*scale*bound(c.roadMax,0,1.5),c.heaveSmooth,dt);
        cooldownAge+=dt;pulseAge+=dt;
        const bool hit=c.rumbleTrigger && fresh && bandRms>=c.threshold && share*100>=c.bandShare;
        if(hit && !above && cooldownAge>=c.cooldown/1000) {pulseAge=0;cooldownAge=0;}
        above=hit;
        const double duration=(std::max)(0.08,c.impactMs/1000);
        const double t=pulseAge/duration;
        const double maxImpact=bound(c.impactMax,0,1.5);
        // Map vibration envelope to bounded low-frequency actuator motion.
        const double energy=hit?bound(bandRms*c.heaveGain,0,1):0;
        rumbleEnvelope=smooth(rumbleEnvelope,energy,c.impactSmooth,dt);
        phase=std::fmod(phase+2*3.141592653589793*bound(c.rumbleHz,1,5)*dt,2*3.141592653589793);
        const double pulse=c.rumbleTrigger && t<1?maxImpact*std::sin(2*3.141592653589793*t)*std::sin(3.141592653589793*t):0;
        const double target=c.continuousRumble?maxImpact*rumbleEnvelope*std::sin(phase):pulse;
        impactFiltered=smooth(impactFiltered,target,c.impactSmooth,dt);
        if(!c.rumbleTrigger || !c.heaveEnabled){rumbleEnvelope=impactFiltered=0;above=false;pulseAge=100;}
        v.impact=bound(impactFiltered,-maxImpact,maxImpact);
        if(!c.randomRoad || !c.heaveEnabled){v.road=roadTarget=roadAge=0;}
        const double limit=bound(c.heaveLimit,0,2.0);
        v.heave=c.heaveEnabled?bound(v.road+v.impact,-limit,limit):0;
        return v;
    }
    static bool SelfTest() {
        RigMotionCore m;RigMotionConfig c;c.randomRoad=true;c.delay=1;c.ramp=1;c.rumbleTrigger=true;
        for(int i=0;i<30;++i){auto v=m.Step(c,45,1,0,false,0,0,0.02);if(v.road!=0 || v.pitch>2 || v.roll<-1.5)return false;}
        double maxRoad=0,maxImpact=0;
        for(int i=0;i<180;++i){auto v=m.Step(c,45,1,0,true,i>=10&&i<20?0.1:0,i>=10&&i<20?0.9:0,0.02);
            maxRoad=(std::max)(maxRoad,std::abs(v.road));maxImpact=(std::max)(maxImpact,std::abs(v.impact));
            if(std::abs(v.heave)>c.heaveLimit+1e-8)return false;}
        RigMotionCore axes;RigMotionConfig a;
        for(int i=0;i<100;++i)axes.Step(a,90,0,0,false,0,0,0.02);
        const auto full=axes.Step(a,450,0,0,false,0,0,0.02);
        if(std::abs(full.roll-a.steerRoll)>0.01)return false;
        axes.Reset();double gasPeak=0,brakePeak=0;RigMotionValues g,br;
        for(int i=0;i<200;++i){g=axes.Step(a,0,1,0,false,0,0,0.02);gasPeak=(std::max)(gasPeak,g.pitch);}
        axes.Reset();
        for(int i=0;i<200;++i){br=axes.Step(a,0,0,1,false,0,0,0.02);brakePeak=(std::max)(brakePeak,-br.pitch);}
        if(gasPeak<0.5 || brakePeak<1 || std::abs(g.pitch)>0.02 || std::abs(br.pitch)>0.06)return false;
        // A disabled haptic source must be exactly zero even during decay.
        c.rumbleTrigger=false;
        for(int i=0;i<20;++i){auto muted=m.Step(c,0,1,0,true,1,1,0.02);if(muted.impact!=0)return false;}
        c.heaveEnabled=false;
        for(int i=0;i<20;++i){auto muted=m.Step(c,0,1,0,true,1,1,0.02);if(muted.heave!=0 || muted.impact!=0 || muted.road!=0)return false;}
        c.heaveEnabled=true;c.rumbleTrigger=true;
        m.Reset();auto v=m.Step(c,0,0,0,false,0,0,0.02);
        return maxRoad>0 && maxRoad<=c.roadMax && maxImpact>0 && maxImpact<=c.impactMax && v.heave==0 && v.pitch==0;
    }
};
