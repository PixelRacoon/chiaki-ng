/* Chiaki extension to SDL 2.30.0 (altered source, see SDL license).
 * Compiled inside SDL_dinputjoystick.c, reuses the already acquired device.
 * Explicit acquisition of the existing exclusively configured joystick; no global
 * gain/autocenter writes, actuator reset, or solo play.
 */
typedef struct ChiakiRigSine {
    LPDIRECTINPUTDEVICE8 device;
    LPDIRECTINPUTEFFECT effect;
    int gain, center;
} ChiakiRigSine;

static int ChiakiRigReadProp(LPDIRECTINPUTDEVICE8 device, REFGUID prop)
{
    DIPROPDWORD data;
    SDL_zero(data);
    data.diph.dwSize = sizeof(data);
    data.diph.dwHeaderSize = sizeof(data.diph);
    data.diph.dwHow = DIPH_DEVICE;
    if (FAILED(IDirectInputDevice8_GetProperty(device, prop, &data.diph))) return -1;
    return (int)data.dwData;
}

/* SDL's joystick polling may ignore acquisition failure. Check it explicitly
 * before creating a force effect. Rebind the existing SDL cooperative level at
 * most once, only when CreateEffect reports NOTEXCLUSIVEACQUIRED.
 * Never send RESET, STOPALL, SETACTUATORS or a global property write. */
static HRESULT ChiakiRigAcquire(LPDIRECTINPUTDEVICE8 device, SDL_bool rebind)
{
    HRESULT hr;
    if(rebind){
        hr=IDirectInputDevice8_Unacquire(device);
        if(FAILED(hr)){SetDIerror("FFB Unacquire",hr);return hr;}
        hr=IDirectInputDevice8_SetCooperativeLevel(device,SDL_HelperWindow,DISCL_EXCLUSIVE|DISCL_BACKGROUND);
        if(FAILED(hr)){SetDIerror("FFB SetCooperativeLevel(EXCLUSIVE|BACKGROUND)",hr);return hr;}
    }
    hr=IDirectInputDevice8_Acquire(device);
    if(FAILED(hr)){
        SDL_SetError("FFB Acquire(EXCLUSIVE) failed (0x%08lx)%s",(unsigned long)hr,
            hr==DIERR_OTHERAPPHASPRIO?" - another application or input backend owns the device":"");
    }
    return hr;
}

__declspec(dllexport) void * SDLCALL ChiakiRigSineCreate(SDL_Joystick *joy, int axisIndex, int *gain, int *center)
{
    int i;
    DWORD axis = 0;
    LONG direction = DI_FFNOMINALMAX;
    DIPERIODIC wave;
    DIEFFECT e;
    DIDEVICEOBJECTINSTANCE object;
    ChiakiRigSine *s;
    HRESULT hr;
    if (!joy || joy->driver != &SDL_WINDOWS_JoystickDriver || !joy->hwdata ||
        joy->hwdata->bXInputDevice || !joy->hwdata->InputDevice ||
        !(joy->hwdata->Capabilities.dwFlags & DIDC_FORCEFEEDBACK)) {
        SDL_SetError("Steering device is not a Classic SDL2 DirectInput force-feedback device");
        return NULL;
    }
    for (i=0;i<joy->hwdata->NumInputs;++i) {
        const input_t *input = &joy->hwdata->Inputs[i];
        if (input->type == AXIS && input->num == axisIndex) { axis=input->ofs; break; }
    }
    if (i==joy->hwdata->NumInputs) { SDL_SetError("Selected steering axis unavailable"); return NULL; }
    SDL_zero(object); object.dwSize=sizeof(object);
    hr=IDirectInputDevice8_GetObjectInfo(joy->hwdata->InputDevice,&object,axis,DIPH_BYOFFSET);
    if (FAILED(hr) || !(object.dwFlags & DIDOI_FFACTUATOR)) {
        SDL_SetError("Selected steering axis is not advertised as a force actuator");return NULL;
    }
    s=(ChiakiRigSine *)SDL_calloc(1,sizeof(*s));
    if (!s) { SDL_OutOfMemory();return NULL; }
    s->device=joy->hwdata->InputDevice;
    IDirectInputDevice8_AddRef(s->device);
    s->gain=ChiakiRigReadProp(s->device,DIPROP_FFGAIN);
    s->center=ChiakiRigReadProp(s->device,DIPROP_AUTOCENTER);
    if(gain)*gain=s->gain;
    if(center)*center=s->center;
    hr=ChiakiRigAcquire(s->device,SDL_FALSE);
    if(FAILED(hr)){
        IDirectInputDevice8_Release(s->device);SDL_free(s);return NULL;
    }
    SDL_zero(wave);wave.dwMagnitude=0;wave.lOffset=0;wave.dwPhase=0;wave.dwPeriod=20000;
    SDL_zero(e);e.dwSize=sizeof(e);e.dwFlags=DIEFF_CARTESIAN|DIEFF_OBJECTOFFSETS;
    e.dwDuration=60000;e.dwGain=DI_FFNOMINALMAX;e.dwTriggerButton=DIEB_NOTRIGGER;
    e.cAxes=1;e.rgdwAxes=&axis;e.rglDirection=&direction;
    e.cbTypeSpecificParams=sizeof(wave);e.lpvTypeSpecificParams=&wave;
    hr=IDirectInputDevice8_CreateEffect(s->device,&GUID_Sine,&e,&s->effect,NULL);
    if(hr==DIERR_NOTEXCLUSIVEACQUIRED || hr==DIERR_NOTACQUIRED || hr==DIERR_INPUTLOST){
        if(s->effect){IDirectInputEffect_Release(s->effect);s->effect=NULL;}
        hr=ChiakiRigAcquire(s->device,SDL_TRUE);
        if(FAILED(hr)){IDirectInputDevice8_Release(s->device);SDL_free(s);return NULL;}
        hr=IDirectInputDevice8_CreateEffect(s->device,&GUID_Sine,&e,&s->effect,NULL);
    }
    if(FAILED(hr) || !s->effect){
        if(s->effect)IDirectInputEffect_Release(s->effect);
        IDirectInputDevice8_Release(s->device);SDL_free(s);SDL_SetError("CreateEffect after explicit Acquire failed (0x%08lx)%s",(unsigned long)hr,hr==DIERR_NOTEXCLUSIVEACQUIRED?" - exclusive access not granted by driver":"");return NULL;
    }
    if((s->gain>=0 && ChiakiRigReadProp(s->device,DIPROP_FFGAIN)!=s->gain) ||
       (s->center>=0 && ChiakiRigReadProp(s->device,DIPROP_AUTOCENTER)!=s->center)){
        IDirectInputEffect_Release(s->effect);IDirectInputDevice8_Release(s->device);SDL_free(s);
        SDL_SetError("Driver changed reported gain/centering on effect creation");return NULL;
    }
    return s;
}

__declspec(dllexport) int SDLCALL ChiakiRigSinePlay(void *handle, int magnitude, int periodUs, int cycles)
{
    ChiakiRigSine *s=(ChiakiRigSine *)handle;
    DIEFFECT e;
    DIPERIODIC wave;
    HRESULT hr;
    if(!s || !s->effect || magnitude<1 || magnitude>500 || periodUs<12500 || periodUs>200000 ||
        cycles<1 || cycles>3 || (periodUs>50000 && (magnitude>50 || cycles!=1))) return SDL_SetError("Direct sine limits exceeded");
    if((s->gain>=0 && ChiakiRigReadProp(s->device,DIPROP_FFGAIN)!=s->gain) ||
       (s->center>=0 && ChiakiRigReadProp(s->device,DIPROP_AUTOCENTER)!=s->center))
        return SDL_SetError("Reported device gain/centering changed");
    SDL_zero(wave);wave.dwMagnitude=(DWORD)magnitude;wave.lOffset=0;wave.dwPhase=0;wave.dwPeriod=(DWORD)periodUs;
    SDL_zero(e);e.dwSize=sizeof(e);e.dwDuration=(DWORD)(periodUs*cycles);
    e.cbTypeSpecificParams=sizeof(wave);e.lpvTypeSpecificParams=&wave;
    hr=IDirectInputEffect_SetParameters(s->effect,&e,DIEP_DURATION|DIEP_TYPESPECIFICPARAMS|DIEP_NORESTART);
    if(FAILED(hr))return SDL_SetError("SetParameters failed (0x%08lx) - output stopped; re-arm only after checking access",(unsigned long)hr);
    hr=IDirectInputEffect_Start(s->effect,1,0); /* never DIES_SOLO */
    if(FAILED(hr))return SDL_SetError("Start failed (0x%08lx)",(unsigned long)hr);
    return 0;
}

__declspec(dllexport) void SDLCALL ChiakiRigSineClose(void *handle)
{
    ChiakiRigSine *s=(ChiakiRigSine *)handle;
    if(!s)return;
    if(s->effect){IDirectInputEffect_Stop(s->effect);IDirectInputEffect_Unload(s->effect);IDirectInputEffect_Release(s->effect);}
    if(s->device)IDirectInputDevice8_Release(s->device);
    SDL_free(s);
}

// Read-only driver state. Neither success nor PLAYING proves actual motor torque.
__declspec(dllexport) int SDLCALL ChiakiRigSineStatus(void *handle, unsigned *effectFlags, unsigned *deviceFlags)
{
    ChiakiRigSine *s=(ChiakiRigSine *)handle;
    DWORD ef=0,df=0;
    int valid=0;
    if(!s || !s->effect || !s->device)return 0;
    if(SUCCEEDED(IDirectInputEffect_GetEffectStatus(s->effect,&ef)))valid|=1;
    if(SUCCEEDED(IDirectInputDevice8_GetForceFeedbackState(s->device,&df)))valid|=2;
    if(effectFlags)*effectFlags=(unsigned)ef;
    if(deviceFlags)*deviceFlags=(unsigned)df;
    return valid;
}
