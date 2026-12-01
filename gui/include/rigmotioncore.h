// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#pragma once
#include <algorithm>
#include <cmath>
#include <random>

// Pure, bounded synthetic cues. No speed/vehicle telemetry is invented.
struct RigMotionConfig {
    double gasPitch=2, brakePitch=-3, steerRoll=-3;
    double pitchSmooth=180, rollSmooth=150, heaveSmooth=90;
    double delay=5, ramp=5, roadMax=0.25, roadInterval=180;
    double lowHz=50, highHz=150, threshold=0.025, bandShare=50;
    double impactMax=0.45, cooldown=300, impactMs=180, heaveLimit=0.8;
    bool randomRoad=false, rumbleTrigger=false;
};
struct RigMotionValues {double pitch=0,roll=0,heave=0,road=0,impact=0,drive=0;};
class RigMotionCore {
    std::mt19937 rng{0x41c1};
    double elapsedGas=0, coast=0, roadAge=0, roadTarget=0, pulseAge=100, cooldownAge=100;
    bool above=false;
    RigMotionValues v;
    static double bound(double x,double lo,double hi){return std::isfinite(x)?std::clamp(x,lo,hi):0;}
    static double smooth(double old,double target,double ms,double dt) {
        return old+(target-old)*(1-std::exp(-dt/(std::max)(0.005,ms/1000)));
    }
public:
    void Reset(){elapsedGas=coast=roadAge=roadTarget=0;pulseAge=cooldownAge=100;above=false;v={};}
    RigMotionValues Step(const RigMotionConfig &c,double steer,double gas,double brake,bool fresh,double bandRms,double share,double dt) {
        dt=bound(dt,0,0.08);steer=bound(steer,-1,1);gas=bound(gas,0,1);brake=bound(brake,0,1);
        v.pitch=smooth(v.pitch,bound(gas*c.gasPitch+brake*c.brakePitch,-5,5),c.pitchSmooth,dt);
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
        // smooth biphasic impact, zero at start and end, no persistent DC offset.
        v.impact=c.rumbleTrigger && fresh && t<1?bound(c.impactMax,0,1.5)*std::sin(2*3.141592653589793*t)*std::sin(3.141592653589793*t):0;
        v.heave=smooth(v.heave,bound(v.road+v.impact,-bound(c.heaveLimit,0,2.0),bound(c.heaveLimit,0,2.0)),c.heaveSmooth,dt);
        return v;
    }
    static bool SelfTest() {
        RigMotionCore m;RigMotionConfig c;c.randomRoad=true;c.delay=1;c.ramp=1;c.rumbleTrigger=true;
        for(int i=0;i<30;++i){auto v=m.Step(c,0.5,1,0,false,0,0,0.02);if(v.road!=0 || v.pitch>2 || v.roll<-1.5)return false;}
        double maxRoad=0,maxImpact=0;
        for(int i=0;i<180;++i){auto v=m.Step(c,0.5,1,0,true,i>=10&&i<20?0.1:0,i>=10&&i<20?0.9:0,0.02);
            maxRoad=(std::max)(maxRoad,std::abs(v.road));maxImpact=(std::max)(maxImpact,std::abs(v.impact));
            if(std::abs(v.heave)>c.heaveLimit+1e-8)return false;}
        m.Reset();auto v=m.Step(c,0,0,0,false,0,0,0.02);
        return maxRoad>0 && maxRoad<=c.roadMax && maxImpact>0 && maxImpact<=c.impactMax && v.heave==0 && v.pitch==0;
    }
};
