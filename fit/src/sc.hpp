// The console's settings (SYSCONF, revolution/sc) as this port's Wii holds
// them: a console of the disc's region set up for a modern television, the rest from the
// settings file (sc.cpp). The Wii Remote's library (wpad.cpp) reads the
// sensor bar, IR sensitivity, speaker volume and rumble from here.
#pragma once

#include <cstdint>

namespace fit {

struct ConsoleSettings {
    bool widescreen = true;       // SCGetAspectRatio: 16:9 (the games widen their pictures) or 4:3
    uint8_t language = 1;         // SC_LANG_*: 1 English (the USA discs also carry 3 French, 4 Spanish)
    uint8_t sound = 1;            // SC_SOUND_MODE_*: 0 mono, 1 stereo, 2 surround
    bool sensor_bar_top = false;  // SCGetWpadSensorBarPosition: 0 below the screen, 1 above
    uint8_t ir_sensitivity = 3;   // SCGetBtDpdSensibility: 1-5, the Wii Menu's default 3
    uint8_t speaker_volume = 88;  // SCGetWpadSpeakerVolume: 0-127, the Wii Menu's default 0x58
    bool rumble = true;           // SCGetWpadMotorMode
};

// Before the game starts (and the menu may change them while it runs).
void set_console_settings(const ConsoleSettings& settings);
const ConsoleSettings& console_settings();
// The Wii Remote's settings a Wii keeps in its SYSCONF (the sensor bar's place, the IR sensitivity,
// rumble, the speaker's volume): from <data folder>/wii-remote.txt, which the player may edit, over a
// console's own SYSCONF in <data folder>/nand/shared2/sys, over the Wii Menu's defaults. Read once, by
// set_console.
void load_wii_remote_settings();
// As they are now (console_settings()), written to wii-remote.txt.
void save_wii_remote_settings();
// WPADSaveConfig's (wpad.cpp): the remote's speaker volume (to 127) and rumble, as WPAD writes them
// into SYSCONF; kept in wii-remote.txt when they change, the other settings left as they are.
void save_wpad_settings(uint8_t speaker_volume, bool rumble);

// SYSCONF's MPLS.MOVIE (Wii Sports Resort): whether the MotionPlus
// introduction movie has been shown on this console. The movie's program sets
// it; here OSExecl does (os.cpp), and it is kept in the data folder.
bool mpls_movie_seen();
void set_mpls_movie_seen();

// As the console reports them: a console of the disc's region (game.hpp's
// area_of: SC_PRODUCT_AREA_JPN 0, USA 1, EUR 2, KOR 7), 60 Hz with progressive
// scan on and a component cable connected, so the games pick their 480p mode
// without asking. A European console is set to 60 Hz (EuRGB60: its TV format
// VI_EURGB60, vi.cpp), as a modern television takes it, so a PAL disc runs at
// the same rate as the others.
inline constexpr uint32_t kProductAreaUsa = 1;
inline constexpr uint32_t kProgressive = 1;
uint32_t product_area();  // SCGetProductArea's, for the game's region
uint32_t eu_rgb60();      // SCGetEuRgb60Mode's: 1 on a European console, none (0) on an NTSC one

}  // namespace fit
