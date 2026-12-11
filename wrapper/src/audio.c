/* SMATE_NOSOUND=1 (set by the test tools): the mate sees a PC without a sound card, as many were in 1999.
   Muting is not enough: Windows keeps a registry entry for every program that opens an audio device
   (HKCU\Software\Microsoft\Internet Explorer\LowRegistry\Audio\PolicyConfig\PropertyStore), so in tests no
   device is opened at all, and no volume is read or set: the volume calls that name a device by number
   (waveOutSetVolume(0, ...), auxSetVolume, the mixer by id) change the program's volume, which Windows keeps
   too. */
#include "common.h"
#include <mmsystem.h>
#include <string.h>

#define DSERR_NODRIVER_ ((HRESULT)0x88780078L)

static BOOL WINAPI my_sndPlaySoundA(LPCSTR sound, UINT flags)
{
    (void)sound;
    (void)flags;
    return TRUE;
}

static BOOL WINAPI my_PlaySoundA(LPCSTR sound, HMODULE mod, DWORD flags)
{
    (void)sound;
    (void)mod;
    (void)flags;
    return TRUE;
}

static UINT WINAPI my_no_devices(void) { return 0; }

static MMRESULT WINAPI my_waveOutOpen(LPHWAVEOUT h, UINT id, LPCWAVEFORMATEX fmt, DWORD_PTR cb, DWORD_PTR inst, DWORD fl)
{
    (void)id; (void)fmt; (void)cb; (void)inst; (void)fl;
    if (h) *h = NULL;
    return MMSYSERR_NODRIVER;
}

static MMRESULT WINAPI my_waveInOpen(LPHWAVEIN h, UINT id, LPCWAVEFORMATEX fmt, DWORD_PTR cb, DWORD_PTR inst, DWORD fl)
{
    (void)id; (void)fmt; (void)cb; (void)inst; (void)fl;
    if (h) *h = NULL;
    return MMSYSERR_NODRIVER;
}

static MMRESULT WINAPI my_midiOutOpen(LPHMIDIOUT h, UINT id, DWORD_PTR cb, DWORD_PTR inst, DWORD fl)
{
    (void)id; (void)cb; (void)inst; (void)fl;
    if (h) *h = NULL;
    return MMSYSERR_NODRIVER;
}

static MMRESULT WINAPI my_midiStreamOpen(LPHMIDISTRM h, LPUINT id, DWORD n, DWORD_PTR cb, DWORD_PTR inst, DWORD fl)
{
    (void)id; (void)n; (void)cb; (void)inst; (void)fl;
    if (h) *h = NULL;
    return MMSYSERR_NODRIVER;
}

static MMRESULT WINAPI my_mixerOpen(LPHMIXER h, UINT id, DWORD_PTR cb, DWORD_PTR inst, DWORD fl)
{
    (void)id; (void)cb; (void)inst; (void)fl;
    if (h) *h = NULL;
    return MMSYSERR_NODRIVER;
}

/* every volume, capability and mixer call: there is no device */
static MMRESULT WINAPI my_no_device2(UINT_PTR dev, DWORD_PTR a)
{
    (void)dev; (void)a;
    return MMSYSERR_NODRIVER;
}

static MMRESULT WINAPI my_no_device3(UINT_PTR dev, DWORD_PTR a, DWORD_PTR b)
{
    (void)dev; (void)a; (void)b;
    return MMSYSERR_NODRIVER;
}

static MCIERROR WINAPI my_mciSendCommandA(MCIDEVICEID id, UINT msg, DWORD_PTR flags, DWORD_PTR params)
{
    (void)id; (void)flags; (void)params;
    return msg == MCI_OPEN ? MCIERR_DEVICE_NOT_INSTALLED : MCIERR_INVALID_DEVICE_ID;
}

static MCIERROR WINAPI my_mciSendStringA(LPCSTR cmd, LPSTR ret, UINT n, HWND cb)
{
    (void)cb;
    if (ret && n) ret[0] = 0;
    return cmd && !_strnicmp(cmd, "open", 4) ? MCIERR_DEVICE_NOT_INSTALLED : MCIERR_INVALID_DEVICE_NAME;
}

static HRESULT WINAPI my_DirectSoundCreate(LPCGUID guid, void **ds, void *outer)
{
    (void)guid; (void)outer;
    if (ds) *ds = NULL;
    return DSERR_NODRIVER_;
}

void audio_install_hooks(HMODULE exe)
{
    char v[8];
    static BOOL logged;
    if (!GetEnvironmentVariableA("SMATE_NOSOUND", v, sizeof v) || v[0] != '1') return;
    if (!logged) log_line("no sound card (SMATE_NOSOUND)"), logged = TRUE;
#define HOOK(dll, fn, with) hook_iat(exe, dll, fn, with, NULL)
    HOOK("winmm.dll", "sndPlaySoundA", my_sndPlaySoundA);
    HOOK("winmm.dll", "PlaySoundA", my_PlaySoundA);
    HOOK("winmm.dll", "PlaySound", my_PlaySoundA);
    HOOK("winmm.dll", "waveOutGetNumDevs", my_no_devices);
    HOOK("winmm.dll", "waveInGetNumDevs", my_no_devices);
    HOOK("winmm.dll", "midiOutGetNumDevs", my_no_devices);
    HOOK("winmm.dll", "mixerGetNumDevs", my_no_devices);
    HOOK("winmm.dll", "auxGetNumDevs", my_no_devices);
    HOOK("winmm.dll", "waveOutOpen", my_waveOutOpen);
    HOOK("winmm.dll", "waveInOpen", my_waveInOpen);
    HOOK("winmm.dll", "midiOutOpen", my_midiOutOpen);
    HOOK("winmm.dll", "midiStreamOpen", my_midiStreamOpen);
    HOOK("winmm.dll", "mixerOpen", my_mixerOpen);
    HOOK("winmm.dll", "waveOutGetVolume", my_no_device2);
    HOOK("winmm.dll", "waveOutSetVolume", my_no_device2);
    HOOK("winmm.dll", "midiOutGetVolume", my_no_device2);
    HOOK("winmm.dll", "midiOutSetVolume", my_no_device2);
    HOOK("winmm.dll", "auxGetVolume", my_no_device2);
    HOOK("winmm.dll", "auxSetVolume", my_no_device2);
    HOOK("winmm.dll", "waveOutGetDevCapsA", my_no_device3);
    HOOK("winmm.dll", "waveInGetDevCapsA", my_no_device3);
    HOOK("winmm.dll", "midiOutGetDevCapsA", my_no_device3);
    HOOK("winmm.dll", "auxGetDevCapsA", my_no_device3);
    HOOK("winmm.dll", "mixerGetDevCapsA", my_no_device3);
    HOOK("winmm.dll", "mixerGetID", my_no_device3);
    HOOK("winmm.dll", "mixerGetLineInfoA", my_no_device3);
    HOOK("winmm.dll", "mixerGetLineControlsA", my_no_device3);
    HOOK("winmm.dll", "mixerGetControlDetailsA", my_no_device3);
    HOOK("winmm.dll", "mixerSetControlDetails", my_no_device3);
    HOOK("winmm.dll", "mciSendCommandA", my_mciSendCommandA);
    HOOK("winmm.dll", "mciSendCommandW", my_mciSendCommandA);   /* otvdm's mmsystem.dll16 */
    HOOK("winmm.dll", "mciSendStringA", my_mciSendStringA);
    HOOK("dsound.dll", "DirectSoundCreate", my_DirectSoundCreate);
#undef HOOK
}
