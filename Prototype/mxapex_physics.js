PHYSICS ---------------- */
const IPW=()=>280*Setup.inertia;             // effective pitch inertia about rear contact
const Phys = {
  reset(atS=2){
    // place bike on the path
    const p=Terrain.samples[Math.floor(atS)%Terrain.samples.length]||Terrain.samples[0];
    this.pos=V3(p.x,Terrain.height(p.x,p.z)+0.86,p.z);
    this.vel=V3();
    this.yaw=Math.atan2(p.tx,p.tz); this.pitch=0; this.roll=0;
    this.yawR=0; this.pitchR=0; this.rollR=0;
    this.springLenF=this.springLenR=0.15;
    this.compF=this.compR=0.3; this.compVF=this.compVR=0;
    this.gear=0; this.rpm=Game.bike.idle; this._Ml=0; this.rearGrace=0; this._FzFf=0; this._FzRf=0; this.wheelSpin=0; this.wheelSpinF=0; this.wheelAngF=0; this.wheelAngR=0;
    this.grounded=true; this.airTime=0; this.crashed=0; this.stand=true; this.frontAirT=0;
    this.ragPos=null; this.ragVel=null;
    this.slipR=0; this.gF=0; this.gR=0; this.stoppie=0;
    this._Ms=0; this._diveRef=0; this._inStop=false; this._FlongF=0;
    /* lazily-initialized fields must also clear, or a respawn inherits ghosts:
       stale _FlongR feeds the wheelie balance a phantom chain pull at spawn */
    this._FlongR=0; this._wasFree=false; this._clutchHit=0; this.rearOnT=0;
    this.gFN=0; this.gRN=0; this.rollV=0; this.footOut=false; this._slideYaw=0;
    this.frontWash=0; this.shake=0;
    this._cF=-1; this._cR=-1; this.frontWash=0; this.velPrevY=0;
    this.crashTimer=0;
  },
  forward(){return V3(Math.sin(this.yaw)*Math.cos(this.pitch),Math.sin(this.pitch),Math.cos(this.yaw)*Math.cos(this.pitch));},
  right(){const f=this.forward();return V3(f.z,0,-f.x).normalize();},

  step(dt){
    const B=Game.bike, I=Input, S=Setup;
    if(this.crashed>0){this.stepCrash(dt);return;}

    /* ----- engine & drivetrain ----- */
    const overall=this.gear>0?B.gears[this.gear-1]*B.primary*B.final*S.gearF:0;
    const wheelRps=this.wheelSpin;                       // rad/s rear wheel
    const clutchIn=I.clutch>0.5;
    let engaged=this.gear>0&&!clutchIn;
    if(Setup.autoClutch&&this.gear>0&&this.rpm<B.idle*1.35&&I.throttle<0.15)engaged=false;

    // rpm follows wheel when engaged, free-revs otherwise
    const targetRpm=engaged?Math.abs(wheelRps)*overall*60/(2*Math.PI):0;
    if(engaged){
      this.rpm=lerp(this.rpm,Math.max(targetRpm,B.idle),clamp(18*dt,0,1));
    }else{
      const revRate=(I.throttle*14000-4500)*dt*1.6;
      this.rpm=clamp(this.rpm+revRate,B.idle,B.limiter);
    }
    this.rpm=clamp(this.rpm,B.idle*0.8,B.limiter);
    // torque curve lookup
    const rn=clamp(this.rpm/B.peakRpm,0,B.limiter/B.peakRpm);
    let tq=0;{const c=B.tqCurve;
      for(let i=0;i<c.length-1;i++)if(rn>=c[i][0]&&rn<=c[i+1][0]){
        tq=lerp(c[i][1],c[i+1][1],(rn-c[i][0])/(c[i+1][0]-c[i][0]));break;}
      if(rn>c[c.length-1][0])tq=c[c.length-1][1];
    }
    if(this.rpm>=B.limiter-100)tq*=0.15;                  // rev limiter
    let driveTq=engaged?I.throttle*tq*B.peakTq*S.map*overall*0.92:0; // at wheel (delivery softened)
    // clutch dump: engaging with revs gives a hit
    if(engaged&&this._wasFree){driveTq*=1.5;this._clutchHit=0.25;}
    this._wasFree=!engaged;

    /* ----- suspension raycast (front & rear contact) ----- */
    const f=this.forward(), r=this.right();
    const a=0.76, b=0.72;                                  // CG to axles
    const stand=this.stand;
    const cgH=stand?1.02:0.88;                             // rider CG effect
    const M=B.mass+B.riderMass;
    const travel=B.travel;

    const contact=(off,spring,damp,comp,compV)=>{
      const wp=V3(this.pos.x+f.x*off,0,this.pos.z+f.z*off);
      const gy=Terrain.height(wp.x,wp.z);
      const axleY=this.pos.y+f.y*off*1.0 - 0.35 - (off>0?Math.sin(this.pitch)*0:0);
      // distance chassis point above ground contact (wheel radius 0.35)
      const chassisY=this.pos.y+Math.sin(this.pitch)*off;
      const x=(gy+0.35+travel)-(chassisY-0.25);            // compression amount
      return {gy,x:clamp(x,0,travel*1.35),wp};
    };
    const cF=contact(a), cR=contact(-b);

    const kF=B.springF*S.spF, kR=B.springR*S.spR;
    const newCompF=cF.x, newCompR=cR.x;
    // damper velocity: skip on first step after reset, clamp to physical range
    const compVF=this._cF<0?0:clamp((newCompF-this._cF)/dt,-5,5);
    const compVR=this._cR<0?0:clamp((newCompR-this._cR)/dt,-5,5);
    this._cF=newCompF; this._cR=newCompR;
    this.compF=newCompF/travel; this.compR=newCompR/travel;

    const dampK=(v)=>v>0?B.dampC*S.daC:B.dampR*S.daR;
    let FzF=newCompF>0?kF*newCompF+dampK(compVF)*compVF:0;
    let FzR=newCompR>0?kR*newCompR+dampK(compVR)*compVR:0;
    FzF=Math.max(0,FzF); FzR=Math.max(0,FzR);
    // bottoming
    if(newCompF>travel)FzF+=kF*8*(newCompF-travel);
    if(newCompR>travel)FzR+=kR*8*(newCompR-travel);
    // suspension can only push so hard: caps kill the moon-launch off steep lips
    FzF=Math.min(FzF,M*19.2*1.45); FzR=Math.min(FzR,M*19.2*1.75);

    // rider fore/aft weight loads the suspension: back-lean sits the rear down
    if(newCompR>0.002)FzR=Math.max(0,FzR+I.riderY*260);
    if(newCompF>0.002)FzF=Math.max(0,FzF-I.riderY*230);
    const gF=newCompF>0.002, gR=newCompR>0.002;
    const wasGrounded=this.grounded;
    this.grounded=gF||gR;
    if(!this.grounded)this.airTime+=dt;else{
      // landing impact check
      if(!wasGrounded&&this.airTime>0.4){
        const impact=-this.velPrevY||0;
        const gp=Math.atan2(Terrain.height(this.pos.x+f.x*1.2,this.pos.z+f.z*1.2)-
                            Terrain.height(this.pos.x-f.x*1.2,this.pos.z-f.z*1.2),2.4)*0.85;
        const rel=(()=>{let a=this.pitch-gp;while(a>Math.PI)a-=2*Math.PI;while(a<-Math.PI)a+=2*Math.PI;return a;})();
        const latV=this.vel.dot(r);
        const posQ=(stand?1.3:0.95)*(1-clamp(Math.abs(I.riderY-0.25)-0.45,0,1)*0.35);
        /* the rider only goes down if physically thrown off the bike */
        if(Math.abs(rel)>2.15){this.crash('FLIPPED SHORT');return;}           // rotation didn't come around
        if(rel<-0.75&&impact>10){this.crash('OVER THE BARS');return;}        // full nose-dive
        /* STYLE SAVE: land a whip with the wheels near-aligned to your travel and
           the bike snaps straight with a wobble — misaligned = highside city */
        const velYaw=Math.atan2(this.vel.x,this.vel.z);
        let yawErr=this.yaw-velYaw;
        while(yawErr>Math.PI)yawErr-=2*Math.PI; while(yawErr<-Math.PI)yawErr+=2*Math.PI;
        if(Math.abs(this.roll)>0.5&&Math.abs(this.roll)<1.22&&Math.abs(yawErr)<0.48){
          this.rollR-=this.roll*5.5; this.roll*=0.5;
          this.vel.x*=0.93; this.vel.z*=0.93;
          this.shake=Math.max(this.shake||0,0.35);
        }
        if(Math.abs(this.roll)>1.0&&Math.abs(latV)>9){this.crash('HIGHSIDED');return;}
        if(Math.abs(this.roll)>1.32){this.crash('LANDED SIDEWAYS');return;}
        if(impact>19*posQ){this.crash('CASED IT');return;}                     // bike stops, rider doesn't
        // harsh case: rider hangs on, but momentum and composure pay the bill
        if(impact>13*posQ){
          const sev=clamp((impact-13*posQ)/(6*posQ),0,1);
          this.vel.x*=1-0.45*sev; this.vel.z*=1-0.45*sev; this.vel.y*=0.25;
          this.pitchR+=(rel<0?-1.4:0.9)*sev;
          this.rollR+=this.roll*2.2*sev;
          Audio.thud(0.7+0.3*sev); this.shake=Math.max(this.shake||0,0.5+0.5*sev);
        }
        // rear-wheel-first in the attack window: suspension soaks it, momentum carries
        const sweet=rel>0.05&&rel<0.55;
        this.pitchR*=sweet?0.18:0.35;
        this.rollR*=0.3; this.yawR*=0.5;
        if(sweet)this.vel.y*=0.82; else this.shake=Math.max(this.shake||0,clamp(impact/22,0,0.45));
        Gfx.spawnRoost(this.pos.clone().setY(cR.gy+0.2),V3(-this.vel.x*0.2,1,-this.vel.z*0.2),14,1.4);
        Audio.thud(clamp(impact/14,0.2,1));
      }
      this.airTime=0;
    }

    /* ----- tire model: slip ratio + slip angle, Pacejka-lite, per wheel ----- */
    const speed=this.vel.length();
    const fwdFlat=V3(f.x,0,f.z).normalize();
    const vFwd=this.vel.dot(fwdFlat);
    const vLat=this.vel.dot(r);
    // soil parameters: loam is loose (spins easy, eats speed), clay is tacky hardpack
    const clay=Terrain.def.soil==='clay';
    const kPeak=clay?0.13:0.20;                // slip ratio at grip peak
    const aPeak=clay?0.18:0.25;                // slip angle (rad) at grip peak
    const muBase=(clay?1.08:1.00)*S.grip;
    const rollDrag=clay?0.22:0.48;             // soft soil rolling drag

    let ax=0, az=0, ay=-19.2;                  // gravity (a touch heavy: feels planted)
    ay+=(FzF+FzR)/M;
    let pitchTq=(FzF*a-FzR*b)/(M*1.15);

    // rider fore/aft weight shift: physically moves load between the wheels
    const shift=I.riderY*B.riderMass*9.8*0.42; // + back → loads the rear
    let FzFe=Math.max(0,FzF-shift), FzRe=Math.max(0,FzR+shift);
    // tire carcass compliance: grip responds to filtered load, not hub chatter
    this._FzFf=lerp(this._FzFf??FzFe,FzFe,clamp(9*dt,0,1));
    this._FzRf=lerp(this._FzRf??FzRe,FzRe,clamp(9*dt,0,1));
    const FzFg=gF?Math.max(FzFe*0.4,this._FzFf):0;
    const FzRg=gR?Math.max(FzRe*0.4,this._FzRf):0;
    pitchTq+=I.riderY*0.9;                     // and a direct body moment

    // grip curve: rises to peak at s=1, falls off to a sliding plateau
    const pace=(s)=>s<=1?s*(1.75-0.75*s):Math.max(0.60,1-0.16*(s-1)); // hooked is KING; sliding costs real drive
    // load sensitivity: overloaded tires lose efficiency
    const muAt=(Fz)=>muBase*clamp(1.06-Fz/(M*9.8*2.6)*0.18,0.8,1.06);

    let rearSlide=0, roostAmt=0;
    if(gR){
      const Iw=0.85;                                         // wheel + drivetrain inertia
      const vRef=Math.max(Math.abs(vFwd),2.6);
      const kap=(this.wheelSpin*B.wheelR-vFwd)/vRef;         // slip ratio
      const alp=Math.atan2(-vLat,Math.abs(vFwd)+0.6);        // slip angle
      const s=Math.hypot(kap/kPeak,alp/aPeak);
      const Fmax=muAt(FzRg)*FzRg;
      const Fmag=Fmax*pace(s);
      const sN=Math.max(s,1e-6);
      let Flong=Fmag*(kap/kPeak)/sN;                         // force opposes slip vector
      let Flat =Fmag*(alp/aPeak)/sN;
      if(kap>kPeak)Flat*=0.82;                               // spinning tire washes sideways
      rearSlide=clamp(s-1,0,1.5);
      roostAmt=clamp(Math.abs(kap)>kPeak?(Math.abs(kap)-kPeak)*3:0,0,1.5)+rearSlide*0.5;
      this.slipR=lerp(this.slipR,clamp(s-0.35,0,1.5),clamp(12*dt,0,1));
      this._FlongR=Flong;                                    // saved for the wheelie balance model
      ax+=(fwdFlat.x*Flong+r.x*Flat)/M;
      az+=(fwdFlat.z*Flong+r.z*Flat)/M;
      // rear wheel speed integrates real torques: drive − ground reaction − brakes
      const brakeTq=I.brakeR*B.brakeR*B.wheelR;
      const ebTq=(engaged&&I.throttle<0.05)?B.engineBrake*overall:0;
      const sgnW=Math.sign(this.wheelSpin||1);
      // soil churn: past the slip peak, a LOADED spinning tire digs — torque rises with
      // both overspeed and load, so the wheel crashes back toward hook-up when it lands
      const churn=clamp(kap-kPeak,0,3)*FzRg*B.wheelR*1.0;
      const wDot=(driveTq-Flong*B.wheelR-churn*sgnW
                  -(Math.abs(this.wheelSpin)>0.5?brakeTq*sgnW:0)
                  -ebTq*sgnW)/Iw;
      this.wheelSpin+=clamp(wDot,-2600,2600)*dt;
      this.wheelSpin=Math.min(this.wheelSpin,(vFwd+2.2*vRef)/B.wheelR);   // spin cap: hook-up stays reachable
      // contact-patch damping; strong kinematic blend near standstill (kills idle jitter)
      const lowV=clamp(1-Math.abs(vFwd)/2.5,0,1);
      this.wheelSpin=lerp(this.wheelSpin,vFwd/B.wheelR,clamp((4+lowV*30+FzRg/700)*dt,0,1)); // load presses it toward rolling
      if(lowV>0.9&&I.throttle<0.05&&driveTq<1)this.wheelSpin=vFwd/B.wheelR; // parked: wheel still
      // brake torque beyond what the ground can react → wheel locks, tire skids
      if(brakeTq+ebTq>Fmax*B.wheelR&&I.brakeR>0.5)this.wheelSpin=lerp(this.wheelSpin,0,clamp(10*dt,0,1));
      if(I.brakeR>0.7&&Math.abs(this.wheelSpin)<1.5)this.wheelSpin=0;    // locked rear
      if(I.brakeR>0.6&&Math.abs(vFwd)>1&&kap<-0.4)Audio.skid(0.4);
      this.rearGrace=0.22;                                   // rear is planted: refresh wheelie grace
      this.rearOnT=(this.rearOnT||0)+dt;                     // continuous rear contact time
    }else{
      this.slipR=lerp(this.slipR,0,5*dt);
      this._FlongR=0;
      this.rearGrace=Math.max(0,(this.rearGrace||0)-dt);
      this.rearOnT=0;
      // air wheel-spin changes are handled in the in-air rotation block (momentum exchange)
    }
    if(gF){
      const IwF=0.6, vRefF=Math.max(Math.abs(vFwd),2.6);
      const kapF=(this.wheelSpinF*B.wheelR-vFwd)/vRefF;
      const alpF=Math.atan2(-vLat-this.yawR*a*0.4,Math.abs(vFwd)+0.6);
      const kPF=kPeak*0.85, aPF=aPeak*0.9;                   // front bites earlier
      const sF=Math.hypot(kapF/kPF,alpF/aPF);
      const FmaxF=muAt(FzFg)*FzFg*0.97;
      const FmagF=FmaxF*pace(sF);
      const sNF=Math.max(sF,1e-6);
      let FlongF=FmagF*(kapF/kPF)/sNF;
      let FlatF =FmagF*(alpF/aPF)/sNF;
      ax+=(fwdFlat.x*FlongF+r.x*FlatF)/M;
      az+=(fwdFlat.z*FlongF+r.z*FlatF)/M;
      this._FlongF=FlongF;                                   // saved for the stoppie moment balance
      // front wheel speed: brake torque vs ground reaction — it can genuinely lock
      const brakeTqF=I.brakeF*B.brakeF*B.wheelR;
      const sgnF=Math.sign(this.wheelSpinF||1);
      const wDotF=(-FlongF*B.wheelR-(Math.abs(this.wheelSpinF)>0.5?brakeTqF*sgnF:0))/IwF;
      this.wheelSpinF+=clamp(wDotF,-2600,2600)*dt;
      const lowVF=clamp(1-Math.abs(vFwd)/2.5,0,1);
      this.wheelSpinF=lerp(this.wheelSpinF,vFwd/B.wheelR,clamp((3+lowVF*30)*dt,0,1));
      if(lowVF>0.9&&I.brakeF<0.05)this.wheelSpinF=vFwd/B.wheelR;
      // brake torque beyond ground reaction → front locks (lateral grip collapses)
      if(brakeTqF>FmaxF*B.wheelR&&I.brakeF>0.6)this.wheelSpinF=lerp(this.wheelSpinF,0,clamp(10*dt,0,1));
      if(I.brakeF>0.75&&Math.abs(this.wheelSpinF)<2)this.wheelSpinF=0;   // locked front
      // washout: front well past the grip peak while leaned over
      const wash=sF>1.28&&Math.abs(this.roll)>0.4&&speed>6;
      this.frontWash=lerp(this.frontWash||0,wash?1:0,(wash?2.1:5)*dt);   // the push develops — you feel it coming
      // front folding is handled in the steering section — the slide plays out, geometry ends it
      // braking weight transfer → nose dive
      pitchTq-=Math.max(0,-FlongF)*cgH/(M*0.8)*1.25;
      this.wheelAngF+=this.wheelSpinF*dt;
      this.frontAirT=0;
    }else{
      this.wheelAngF+=this.wheelSpinF*dt;
      this._FlongF=0;
      this.frontWash=lerp(this.frontWash||0,0,4*dt);
      this.frontAirT=(this.frontAirT||0)+dt;
    }
    this.gFN=FzFe; this.gRN=FzRe;

    // aero drag + soil rolling resistance
    const drag=0.34*(stand?1.18:1.0);
    ax-=this.vel.x*drag*speed/M; az-=this.vel.z*drag*speed/M;
    if(this.grounded&&Math.abs(vFwd)>0.3){
      ax-=fwdFlat.x*Math.sign(vFwd)*rollDrag; az-=fwdFlat.z*Math.sign(vFwd)*rollDrag;
    }

    /* ----- steering / lean model ----- */
    const leanIn=I.lean;
    if(this.grounded){
      // target roll from input, speed-scaled; rider hang-off adds lean authority
      const maxLean=1.05;
      const tgt=clamp(leanIn*(0.35+clamp(speed/26,0,1)*0.7)+I.riderX*0.18,-maxLean,maxLean);
      const rate=B.leanRate*(stand?1.15:0.95);
      // second-order lean: the chassis carries roll momentum (MX Bikes weight)
      this.rollV=(this.rollV||0)+((tgt-this.roll)*30*rate/2.6-(this.rollV||0)*9.5)*dt;
      this.roll+=this.rollV*dt;
      /* front folding: as the front pushes past its peak, steering authority dies
         and the bike falls into the slide — the lowside plays out until the bars dig */
      const fold=clamp((this.frontWash||0)-0.35,0,0.65)/0.65;
      this.roll+=Math.sign(this.roll||leanIn||1)*fold*1.5*dt;
      // yaw rate from lean (bicycle model-ish) + direct steer at low speed
      const yawFromLean=speed>0.5?(Math.tan(this.roll)*9.81/Math.max(speed,4))*1.35*(1-fold*0.85):0;
      const lowSteer=leanIn*clamp(1-speed/9,0,1)*1.8;
      const bermAssist=1+clamp(-Terrain.normal(this.pos.x,this.pos.z).dot(r)*Math.sign(this.roll)*2,0,0.6);
      this.yawR=lerp(this.yawR,(yawFromLean*bermAssist+lowSteer),clamp(10*dt,0,1));
      // rear slide steps the tail out — steer with the rear, bike yaws into the drift
      this.yawR+=rearSlide*leanIn*1.6*dt*60*0.02;
      this.footOut=this.grounded&&Math.abs(this.roll)>0.5&&(this.slipR>0.5||Math.abs(vLat)>3);
      this._slideYaw=lerp(this._slideYaw||0,clamp(-Math.atan2(-vLat,Math.abs(vFwd)+0.6),-1,1)*clamp(this.slipR-0.35,0,1)*1.5*(this.footOut?1.35:1),clamp(6*dt,0,1)); // foot down = pivot the bike
      this.yaw+=(this._slideYaw||0)*dt;
      this.yaw+=this.yawR*dt;
      // pitch: with the front wheel down, chassis relaxes to terrain slope;
      // with the front UP (wheelie), pitch balances on the rear axle Track-Day-R style
      const gndPitch=Math.atan2(Terrain.height(this.pos.x+f.x*1.2,this.pos.z+f.z*1.2)-
                                Terrain.height(this.pos.x-f.x*1.2,this.pos.z-f.z*1.2),2.4)*0.85;
      /* WHEELIE (Track-Day-R style): net moment about the rear contact patch.
         Drive force × CG height lifts; gravity × CG offset restores; rider
         fore/aft moves the CG; rear brake is the parachute. The same moment
         governs lofting the front AND balancing past the pivot. */
      const hCG=0.68+(stand?0.10:0)-I.riderY*0.06;           // CG height over rear contact
      const bCG=b*0.92-I.riderY*0.16;                        // CG ahead of rear contact
      const rp=this.pitch-gndPitch;
      const dH=bCG*Math.cos(rp)-hCG*Math.sin(rp);
      const Fl=this._FlongR||0, Fbr=I.brakeR*B.brakeR;
      const hook=clamp(1.25-this.slipR*0.6,0.45,1.25);       // hooked up = full chain pull; spinning = no loft
      const MliftRaw=(Fl*0.45*hook-Fbr*2.8)*hCG-M*9.8*dH+I.riderY*720; // rear brake is a REAL parachute (cover it)
      this._Ml=lerp(this._Ml||0,MliftRaw,clamp((MliftRaw<(this._Ml||0)?22:20)*dt,0,1)); // throttle/brake response is immediate
      if(I.throttle<0.08)this._Ml=Math.min(this._Ml,MliftRaw);  // chop = the lift is GONE this instant
      const Mlift=this._Ml;
      /* STOPPIE (mirror of the wheelie): net moment about the FRONT contact patch.
         Braking force × CG height lifts the REAR; gravity × CG offset behind the
         front contact restores; rider forward feeds it, rider back kills it.
         Same geometry-honest balance — past the pivot it's an endo, not a script. */
      const hCGf=0.88+(stand?0.10:0)+I.riderY*0.05;          // CG height over front contact
      const bCGf=a*1.05+I.riderY*0.18;                       // CG behind front contact
      const rpF=-(this.pitch-gndPitch);                      // nose-down attitude, positive
      /* fork dive is suspension travel, not rotation about the front patch — the
         restoring geometry only degrades once the rear wheel actually leaves the
         ground. Reference the dive attitude at liftoff and measure rotation past it. */
      if(gR)this._diveRef=rpF;
      const sAng=gR?0:clamp(rpF-(this._diveRef||0),0,1.4);   // true rotation about the pivot
      const dHf=bCGf*Math.cos(sAng)-hCGf*Math.sin(sAng);
      const FbrF=Math.max(0,-(this._FlongF||0));             // real braking force at the patch
      const MstopRaw=FbrF*hCGf-M*9.8*dHf-I.riderY*480;       // rider back = restoring
      this._Ms=lerp(this._Ms||0,MstopRaw,clamp(20*dt,0,1));
      if(I.brakeF<0.08)this._Ms=Math.min(this._Ms,MstopRaw); // brake release = the lift is GONE
      const Mstop=this._Ms;
      const Iwl=IPW();
      const onFace=Math.abs(gndPitch)>0.18;                 // jump faces are for jumping, not lofting
      const calm=Math.abs(compVR)<2.2&&Math.abs(compVF)<2.2; // whoop chatter can't fake a loft
      if(gF){
        if(Mlift>0&&!onFace&&calm){                          // front going light: loft phase
          // pivot is the rear contact patch — suspension acts AT the pivot, no moment
          this.pitchR+=Mlift/Iwl*dt*1.0;                     // weightier, committed lift (MX Bikes pace)
          this._inStop=false;
          this.pitchR-=this.pitchR*0.85*dt;                  // light damping only
          // spinning rear = gyro rail: the wheelie tracks straight instead of wandering
          const LwG=this.wheelSpin*0.85;
          this.rollR-=this.rollR*clamp(LwG*0.012,0,0.9)*dt*8;
          this.yawR -=this.yawR *clamp(LwG*0.010,0,0.8)*dt*8;
          this.pitchR+=I.riderY*1.2*dt;
          this.pitchR=clamp(this.pitchR,-2.1,2.1);
          this.pitch+=this.pitchR*dt;
          this.pitch=lerp(this.pitch,gndPitch,clamp(0.6*dt,0,1));
        }else if((Mstop>0&&!onFace&&calm&&FbrF>M*1.6)||(this._inStop&&sAng>0.04)){ // stoppie: entry or riding it out
          // pivot is the front contact patch — same rules as the loft, inverted;
          // on release, gravity's restoring moment lowers the rear at its own honest rate.
          // Latched on entry: whoop-face chatter with the rear momentarily light is NOT a stoppie.
          if(!this._inStop){this._inStop=true;
            // dive rotation was constrained motion (fork compressing) — its energy is
            // in the springs, not free angular momentum about the new pivot
            this.pitchR*=0.35;
          }
          this.pitchR-=Mstop/Iwl*dt*1.1;
          this.pitchR-=this.pitchR*1.3*dt;                   // light damping only
          this.pitchR+=I.riderY*1.3*dt;                      // body english fights it
          this.pitchR=clamp(this.pitchR,-2.1,2.1);
          this.pitch+=this.pitchR*dt;
          this.pitch=lerp(this.pitch,gndPitch,clamp(0.5*dt,0,1));
        }else{                                               // planted: chassis follows terrain
          this.pitchR=lerp(this.pitchR,0,clamp(9*dt,0,1));
          this.pitchR+=clamp(pitchTq,-8,8)*dt*2.2;
          // longitudinal force at the contact patch vs CG height = weight transfer:
          // drive squats the rear (nose up), braking dives the nose
          this.pitchR+=clamp((this._FlongR||0)*cgH/(M*1.15),-3.5,3.5)*dt*0.6;
          this.pitchR+=I.riderY*2.3*dt*(stand?1.25:1);
          this.pitch+=this.pitchR*dt;
          const sagRate=6.5*(1-clamp(FbrF/(M*9.8),0,0.30));  // hard braking loosens the sag hold
          this.pitch=lerp(this.pitch,gndPitch+I.riderY*0.05,clamp(sagRate*dt,0,1)); // sag attitude
          this._inStop=false;
        }
        // stoppie telemetry: how far past level the nose is buried under braking
        this.stoppie=I.brakeF>0.1?clamp(rpF/0.9,0,1):lerp(this.stoppie||0,0,6*dt);
      }else if(gR){
        this.pitchR+=Mlift/Iwl*dt;                           // pure balance on the rear
        this.pitchR-=this.pitchR*1.15*dt;
        this.pitchR=clamp(this.pitchR,-2.1,2.1);
        this.pitch+=this.pitchR*dt;
      }
      // past vertical-ish the rear wheel walks under and the bike rotates airborne —
      // no scripted crash: if it can come around, it comes around (backflip!)
      if(this.pitch>1.62&&this.pitchR>0.2){
        this.grounded=false; this.airTime=0.14; this.pos.y+=0.12; this.vel.y+=1.2;
      }
      /* stoppie forgiveness: inside a stoppie the angle alone doesn't eject you —
         the crash comes when the geometry truly knocks the body off: bars digging
         (-83deg) or rotation so fast past the balance point the rider is bucked. */
      if(this.pitch<-(this._inStop?1.45:1.15)){this.crash('OVER THE BARS');return;}
      if(this._inStop&&sAng>0.85&&this.pitchR<-1.7){this.crash('BUCKED OFF');return;}
      if(Math.abs(this.roll)>1.38&&speed>4){this.crash('LOWSIDED');return;} // bike is ON its side
    }else{
      /* ----- IN-AIR: rigid-body rotational dynamics -----
         Torque-based model: inputs apply torque against real moments of inertia,
         so rotation is committed — it persists until countered. Rider weight
         shift is the primary control; wheel spin-up/down exchanges angular
         momentum with the chassis (panic rev, brake tap, clutch kick); spinning
         wheels add subtle gyroscopic stabilization + precession. */
      const IP=42*S.inertia, IR=20*S.inertia, IY=32*S.inertia;  // kg·m² pitch/roll/yaw
      const Iw=0.85, IwF=0.6;                                   // wheel inertias
      if(this.rearGrace>0&&this.pitch>0.3&&(this.frontAirT||0)>0.35){
        /* wheelie hop: the rear left the dirt for a beat — gravity still owns the
           balance, rider fore/aft still trims it. No free-fall loophole. */
        const hCGg=0.68+(stand?0.10:0)-I.riderY*0.06;
        const bCGg=b*0.92-I.riderY*0.16;
        const dHg=bCGg*Math.cos(this.pitch)-hCGg*Math.sin(this.pitch);
        this.pitchR+=(-M*9.8*dHg+I.riderY*720)/IPW()*dt;
      }
      if(wasGrounded){                        // carry takeoff rotation (trim extremes only)
        this.pitchR=clamp(this.pitchR,-0.9,0.9);
        this.rollR=clamp(this.rollR,-2.2,2.2);
        this.yawR=clamp(this.yawR,-2.2,2.2);
        /* SCRUB: leaving the lip leaned over REDIRECTS the launch impulse.
           Vertical pop converts to sideways squirt + kept forward speed — you fly
           lower, flatter, and OFF-ANGLE toward the lean, not just "less up". */
        const scrub=clamp(Math.abs(this.roll)*0.42+Math.abs(I.riderX)*0.18,0,0.42);
        if(this.vel.y>1.5){
          const bled=this.vel.y*scrub;
          this.vel.y-=bled;                                    // lower...
          const sd=Math.sign(this.roll||I.riderX||1);
          const rsx=f.z, rsz=-f.x;                             // bike-right (flat)
          this.vel.x+=rsx*sd*bled*0.55;                        // ...squirting toward the lean
          this.vel.z+=rsz*sd*bled*0.55;
          this.vel.x+=f.x*bled*0.30;                           // ...and keeping drive speed
          this.vel.z+=f.z*bled*0.30;
          this.yawR+=sd*scrub*1.1;                             // nose swings off-angle
        }
        this.rollR+=Math.sign(this.roll||I.riderX)*scrub*1.4; // the whip throws sideways
      }
      // --- rider weight shift: primary air control (torque, not rate) ---
      const auth=S.riderAuth;
      const commit=Math.abs(I.riderY)>0.85?3.4:1;               // full-send body = flip authority
      this.pitchR+=(I.riderY*80*commit*auth)/IP*dt;             // back(+)=nose up, fwd=nose down
      // WHIP: body throw + bar input; OPPOSITE lean-vs-body multiplies the throw (Reflex-style)
      const whipX=I.riderX, barX=leanIn;
      const oppo=whipX*barX<-0.05?1.5:1.0;                      // scissor inputs = big whip
      this.rollR +=(whipX*96*oppo*auth)/IR*dt;                  // body = roll throw
      this.yawR  +=((barX*48+whipX*18)*oppo*auth)/IY*dt;        // bars = yaw throw, rear swings out
      // --- wheel angular-momentum exchange (secondary rotational control) ---
      const w0=this.wheelSpin, wF0=this.wheelSpinF;
      const realAir=this.airTime>0.12;        // whoop skims aren't flights
      if(engaged&&realAir){                   // throttle spins the rear up (panic rev / clutch kick)
        const cap=B.limiter*Math.PI/30/Math.max(overall,0.1);   // engine-matched wheel speed
        this.wheelSpin=Math.min(this.wheelSpin+driveTq/(Iw*3)*dt,cap);
      }
      this.wheelSpin=Math.max(0,this.wheelSpin
        -I.brakeR*(B.brakeR*B.wheelR)/Iw*dt-this.wheelSpin*0.05*dt);
      this.wheelSpinF=Math.max(0,this.wheelSpinF
        -I.brakeF*(B.brakeF*B.wheelR)/IwF*dt-this.wheelSpinF*0.02*dt);
      // conservation: chassis reacts opposite the wheels' spin change (real flights only)
      if(realAir)this.pitchR+=(Iw*(this.wheelSpin-w0)+IwF*(this.wheelSpinF-wF0))/IP;
      // --- gyroscopic stabilization + precession from spinning wheels ---
      const Lw=(this.wheelSpin*Iw+this.wheelSpinF*IwF)*S.gyro;  // wheel angular momentum
      this.rollR-=this.rollR*Lw*0.30/IR*dt;                     // spin the rear up (throttle) and
      this.yawR -=this.yawR *Lw*0.30/IY*dt;                     // the gyro pulls the whip straight
      this.yawR +=this.rollR*(6.5+Lw*0.35)/IY*dt;               // ...and couples them: whips carve
      this.rollR-=this.yawR *Lw*0.18/IR*dt;
      // --- THROTTLE STRAIGHTENS THE WHIP: panic rev pulls the chassis back in
      //     line with the flight path (gyro rise + chain torque reaction). The
      //     harder you're sideways, the more the rev fights to square you up. ---
      if(realAir&&I.throttle>0.15&&speed>4){
        const vh=Math.atan2(this.vel.x,this.vel.z);            // flight heading
        let mis=vh-this.yaw;
        while(mis>Math.PI)mis-=Math.PI*2; while(mis<-Math.PI)mis+=Math.PI*2;
        const pull=I.throttle*(26+Lw*0.9);
        this.yawR+=clamp(mis,-1.2,1.2)*pull/IY*dt;             // nose chases the heading
        this.rollR-=this.roll*I.throttle*(9+Lw*0.4)/IR*dt;     // lean levels out
        this.yawR-=this.yawR*I.throttle*1.5*dt;                // residual swing dies
      }
      // --- rotational aero drag: rotations bleed off naturally, never instantly ---
      const rd=S.rotDrag;
      this.pitchR-=this.pitchR*(0.10+0.17*Math.abs(this.pitchR))*rd*dt;
      this.rollR -=this.rollR *(0.10+0.15*Math.abs(this.rollR ))*rd*dt;
      this.yawR  -=this.yawR  *(0.12+0.22*Math.abs(this.yawR  ))*rd*dt;
      // integrate (rate sanity caps)
      this.pitchR=clamp(this.pitchR,-4.5,4.5);
      this.rollR=clamp(this.rollR,-5,5);
      this.yawR=clamp(this.yawR,-5,5);
      this.pitch+=this.pitchR*dt;
      this.roll+=this.rollR*dt;
      this.yaw+=this.yawR*dt;
      if(this.pitch>Math.PI)this.pitch-=Math.PI*2;             // full flips wrap around
      if(this.pitch<-Math.PI)this.pitch+=Math.PI*2;
    }

    /* ----- integrate ----- */
    this.velPrevY=this.vel.y;
    this.vel.x+=ax*dt; this.vel.y+=ay*dt; this.vel.z+=az*dt;
    // grounded: stick vertical velocity to suspension solution
    if(this.grounded&&this.vel.y<-0.5&&newCompR>0.02&&newCompF>0.02)this.vel.y*=0.8;
    this.pos.addScaledVector(this.vel,dt);

    /* hard floor: SAFETY NET ONLY — sits below suspension bottom-out (CG ~0.5 at
       full compression) so it never interferes with the suspension doing its job.
       Suspension bottoming forces own the normal case; this catches tunneling. */
    const gy=Terrain.height(this.pos.x,this.pos.z);
    if(this.pos.y<gy+0.45){this.pos.y=gy+0.45;if(this.vel.y<0)this.vel.y*=-0.12;}
    // numeric safety net: if anything blew up, quietly respawn
    if(!isFinite(this.pos.x+this.pos.y+this.pos.z+this.vel.x+this.vel.y+this.vel.z+
                 this.pitch+this.roll+this.yaw+this.pitchR+this.rollR+this.yawR)){
      const nr=Terrain.nearest(isFinite(this.pos.x)?this.pos.x:0,isFinite(this.pos.z)?this.pos.z:0);
      this.reset(nr.i>=0?nr.i:0);return;
    }
    // world bounds
    const H=Terrain.half-6;
    if(Math.abs(this.pos.x)>H||Math.abs(this.pos.z)>H){
      this.pos.x=clamp(this.pos.x,-H,H);this.pos.z=clamp(this.pos.z,-H,H);
      this.vel.multiplyScalar(0.5);
    }

    // wheel visual spin
    this.wheelAngR+=this.wheelSpin*dt;

    // roost
    if(roostAmt>0.12&&gR){
      const back=V3(-fwdFlat.x*(4+speed*0.4),0,-fwdFlat.z*(4+speed*0.4));
      Gfx.spawnRoost(V3(this.pos.x-fwdFlat.x*0.8,cR.gy+0.15,this.pos.z-fwdFlat.z*0.8),back,
        Math.ceil(roostAmt*4),1);
    }

    // stance toggle (consume edge: step runs multiple substeps per frame)
    if(Input.stanceT){this.stand=!this.stand;Input.stanceT=false;}

    // gearbox
    if(Input.shiftUp){if(this.gear<B.gears.length){this.gear++;Audio.shift();}Input.shiftUp=false;}
    if(Input.shiftDn){if(this.gear>0){this.gear--;Audio.shift();}Input.shiftDn=false;}
  },

  crash(msg){
    this.crashed=1; this.crashTimer=2.6; this.crashMsg=msg;
    this.crashVel=this.vel.clone(); this.crashSpinY=(Math.random()-0.5)*6;
    this.crashSpinX=2+Math.random()*3;
    // rider ejection: launch a ragdoll off the bike carrying the bike's momentum
    this.ragPos=this.pos.clone(); this.ragPos.y+=0.55;
    this.ragVel=this.vel.clone().multiplyScalar(1.05);
    this.ragVel.y=Math.max(this.ragVel.y*0.4,0)+3.2+Math.random()*2.2;
    this.ragVel.x+=(Math.random()-0.5)*3.5; this.ragVel.z+=(Math.random()-0.5)*3.5;
    this.ragRot={x:0,y:this.yaw,z:0};
    this.ragRotV={x:4+Math.random()*5,y:(Math.random()-0.5)*7,z:(Math.random()-0.5)*8};
    Audio.thud(1);
    UI.showMsg('EJECTED — '+msg+'  ·  RESETTING…');
    Game.lapInvalid=true;
  },
  stepCrash(dt){
    this.crashTimer-=dt;
    this.vel.multiplyScalar(1-2.4*dt); this.vel.y-=18*dt;
    const gy=Terrain.height(this.pos.x,this.pos.z);
    this.pos.addScaledVector(this.vel,dt);
    if(this.pos.y<gy+0.4){this.pos.y=gy+0.4;this.vel.y=0;this.vel.multiplyScalar(0.85);}
    this.roll+=this.crashSpinX*dt; this.yaw+=this.crashSpinY*dt;
    this.crashSpinX*=1-3*dt;this.crashSpinY*=1-2*dt;
    // ragdoll: gravity, ground bounces with friction, tumble that damps out
    if(this.ragPos){
      const rp=this.ragPos, rv=this.ragVel, rr=this.ragRot, rw=this.ragRotV;
      rv.y-=19.2*dt; rp.addScaledVector(rv,dt);
      // keep the body inside the world
      const hf=Terrain.half-2;
      rp.x=clamp(rp.x,-hf,hf); rp.z=clamp(rp.z,-hf,hf);
      const rgy=Terrain.height(rp.x,rp.z)+0.9;               // full extended-limb clearance
      if(rp.y<rgy){
        rp.y=rgy;
        if(rv.y<-2.5)Audio.thud(clamp(-rv.y/10,0.2,0.8));
        rv.y*=-0.28; rv.x*=0.55; rv.z*=0.55;
        rw.x*=0.45; rw.y*=0.6; rw.z*=0.45;
        // settled: body lies down flat instead of spinning through the dirt
        if(Math.hypot(rv.x,rv.z)<3&&Math.abs(rv.y)<1.5){
          const lie=rr.x>0?Math.PI/2:-Math.PI/2;
          rr.x=lerp(rr.x,lie,clamp(6*dt,0,1));
          rr.z=lerp(rr.z,0,clamp(4*dt,0,1));
          rw.x*=1-6*dt; rw.z*=1-6*dt;
        }
      }
      if(!isFinite(rp.x+rp.y+rp.z)){rp.set(this.pos.x,this.pos.y+1,this.pos.z);rv.set(0,0,0);}
      rr.x+=rw.x*dt; rr.y+=rw.y*dt; rr.z+=rw.z*dt;
      rw.x*=1-1.4*dt; rw.y*=1-1.1*dt; rw.z*=1-1.4*dt;
    }
    if(this.crashTimer<=0){
      const nr=Terrain.nearest(this.pos.x,this.pos.z);
      this.reset(nr.i>=0?nr.i:0);
      UI.hideMsg();
    }
  }
};

/* ---------------- AUDIO (synth engine) ---------------- */
const Audio = {
  init(){
    if(this.ctx)return;
    const C=this.ctx=new (window.AudioContext||window.webkitAudioContext)();
    this.master=C.createGain();this.master.gain.value=0.6;this.master.connect(C.destination);
    // engine: two saws + noise through lowpass
    this.o1=C.createOscillator();this.o1.type='sawtooth';
    this.o2=C.createOscillator();this.o2.type='square';
    this.g1=C.createGain();this.g2=C.createGain();
    this.g1.gain.value=0;this.g2.gain.value=0;
    this.lp=C.createBiquadFilter();this.lp.type='lowpass';this.lp.frequency.value=900;this.lp.Q.value=2.5;
    this.o1.connect(this.g1).connect(this.lp);
    this.o2.connect(this.g2).connect(this.lp);
    this.lp.connect(this.master);
    this.o1.start();this.o2.start();
    // noise buffer for exhaust rasp / skid
    const nb=C.createBuffer(1,C.sampleRate,C.sampleRate);
    const d=nb.getChannelData(0);for(let i=0;i<d.length;i++)d[i]=Math.random()*2-1;
    this.noise=C.createBufferSource();this.noise.buffer=nb;this.noise.loop=true;
    this.ng=C.createGain();this.ng.gain.value=0;
    this.nf=C.createBiquadFilter();this.nf.type='bandpass';this.nf.frequency.value=600;
    this.noise.connect(this.nf).connect(this.ng).connect(this.master);
    this.noise.start();
  },
  update(rpm,thr,dt){
    if(!this.ctx||!Setup.sound){if(this.ctx)this.master.gain.value=0;return;}
    this.master.gain.value=0.55;
    const f=rpm/60*2;                                   // firing freq-ish
    this.o1.frequency.value=f;
    this.o2.frequency.value=f*0.5;
    const v=0.10+thr*0.16;
    this.g1.gain.value=v;this.g2.gain.value=v*0.9;
    this.lp.frequency.value=500+rpm*0.16+thr*900;
    this.ng.gain.value=Math.max(this.ng.gain.value-3*dt,thr*0.05);
    this.nf.frequency.value=800+rpm*0.1;
  },
  skid(v){if(this.ctx&&Setup.sound)this.ng.gain.value=Math.max(this.ng.gain.value,v*0.22);},
  thud(v){
    if(!this.ctx||!Setup.sound)return;
    const C=this.ctx,o=C.createOscillator(),g=C.createGain();
    o.type='sine';o.frequency.setValueAtTime(90,C.currentTime);
    o.frequency.exponentialRampToValueAtTime(35,C.currentTime+0.18);
    g.gain.setValueAtTime(0.7*v,C.currentTime);
    g.gain.exponentialRampToValueAtTime(0.001,C.currentTime+0.24);
    o.connect(g).connect(this.master);o.start();o.stop(C.currentTime+0.26);
  },
  shift(){
    if(!this.ctx||!Setup.sound)return;
    const C=this.ctx,o=C.createOscillator(),g=C.createGain();
    o.type='square';o.frequency.value=260;
    g.gain.setValueAtTime(0.12,C.currentTime);
    g.gain.exponentialRampToValueAtTime(0.001,C.currentTime+0.06);
    o.connect(g).connect(this.master);o.start();o.stop(C.currentTime+0.07);
  }
};

/* ---------------- 