// mpc_mpe.h - MPE (MIDI Polyphonic Expression) settings, and the private VST2 extension through which the MPC
// sets them.
//
// SPDX-License-Identifier: MIT
//
// You do not include this file yourself: mpc_plugin.h does. A plugin opts in with enableMpe() in its constructor
// (see mpc::Plugin and docs/mpe.md). This file holds the parts that a host needs too, so it depends on nothing but
// <cstdint>:
//
//   * mpc::MpeSettings - the standard MPE setup every MPE plugin holds: on/off, zone, number of note channels and
//     per-note pitch bend range. Its fields are stored in the plugin's standard MPE parameters (mpc::kMpeParamIds),
//     so they are saved with the plugin's state and shown in its UI.
//   * The "MPC MPE settings" extension (kMpcMpeExtensionMagic): the opcodes and struct the MPC uses to read and
//     write those settings. It only ever goes host -> plugin.
//
// THE EXTENSION (version 1)
//   Discovery:  effCanDo("mpcMPESettings") returns 1. (effCanDo("MPE") also returns 1, as for any MPE plugin.)
//   Get:        dispatcher(effVendorSpecific, index = kMpcMpeExtensionMagic, value = kMpcMpeGet, ptr = MpcMpeSettingsData*)
//               The host fills in structSize; the plugin fills in the rest and returns 1.
//   Set:        dispatcher(effVendorSpecific, index = kMpcMpeExtensionMagic, value = kMpcMpeSet, ptr = const MpcMpeSettingsData*)
//               The plugin writes its MPE parameters, tells the host about each one that changed
//               (audioMasterAutomate), and returns 1. Like the MPC's own MPE synths, turning MPE on through Set also
//               turns the plugin's "MPE Parameter Lock" on, so that loading a preset keeps the MPC's MPE setup.
//   Anything else returns 0. Set and Get are made from the host's UI/message thread, never from the audio thread.
//
// CHANNEL NUMBERS (0-based, as in the MPC's own MPE interface)
//   Lower Zone:    master channel 0, note channels 1 .. lastNoteChannel        (numChannels = lastNoteChannel)
//   Upper Zone:    master channel 15, note channels firstNoteChannel .. 14     (numChannels = 15 - firstNoteChannel)
//   Multi Channel: (mode 2) has no master channel and no place in the standard MPE UI. A plugin treats it as the
//                  Lower Zone with numChannels = lastNoteChannel, as the MPC's own MPE synths do.
//   Get reports Lower Zone as first = 1, last = numChannels, and Upper Zone as first = 15 - numChannels, last = 14.

#ifndef MPC_MPE_H
#define MPC_MPE_H

#include <cstdint>

namespace mpc {

// ---------------------------------------------------------------------------
// The standard MPE setup
// ---------------------------------------------------------------------------

enum class MpeZone : int { Lower = 0, Upper = 1 };

struct MpeSettings
{
    static constexpr int kMaxChannels = 15;
    static constexpr int kMaxBendRange = 96;      // semitones; the MPC's MPE preference allows 0..96

    bool    enabled = false;          // "MPE On"
    MpeZone zone = MpeZone::Lower;    // "MPE Zone": Lower Zone / Upper Zone
    int     numChannels = 15;         // "MPE Channels": note (member) channels, 1..15
    int     bendRange = 48;           // "MPE Bend Range": per-note pitch bend range +/- semitones, 0..96

    // The zone's master channel (0-based): zone-wide pitch bend, pressure and controllers arrive here.
    int masterChannel() const { return zone == MpeZone::Lower ? 0 : 15; }
    // The range of note channels (0-based, inclusive).
    int firstNoteChannel() const { return zone == MpeZone::Lower ? 1 : 15 - clampedChannels(); }
    int lastNoteChannel() const  { return zone == MpeZone::Lower ? clampedChannels() : 14; }
    bool isNoteChannel(int ch) const   { return ch >= firstNoteChannel() && ch <= lastNoteChannel(); }
    bool isMasterChannel(int ch) const { return ch == masterChannel(); }

    int clampedChannels() const { return numChannels < 1 ? 1 : (numChannels > kMaxChannels ? kMaxChannels : numChannels); }

    bool operator==(const MpeSettings& o) const
    { return enabled == o.enabled && zone == o.zone && numChannels == o.numChannels && bendRange == o.bendRange; }
    bool operator!=(const MpeSettings& o) const { return !(*this == o); }
};

// ---------------------------------------------------------------------------
// The standard MPE parameters. Ids, names and choices are fixed: the MPC and the generated MPE settings UI find the
// parameters by these ids, and saved projects by these ids too. enableMpe() appends them in this order.
// ---------------------------------------------------------------------------

// MIDI Settings (always present when MPE is enabled)
#define MPC_MPE_LOCK_ID         "mpe_lock"          // "MPE Parameter Lock"   bool: presets do not change MIDI Settings
#define MPC_MPE_ON_ID           "mpe_on"            // "MPE On"               bool
#define MPC_MPE_ZONE_ID         "mpe_zone"          // "MPE Zone"             choice: Lower Zone, Upper Zone
#define MPC_MPE_CHANNELS_ID     "mpe_channels"      // "MPE Channels"         int 1..15
#define MPC_MPE_BEND_RANGE_ID   "mpe_bend_range"    // "MPE Bend Range"       int 0..96 semitones
// MPE Performance (always present when MPE is enabled)
#define MPC_MPE_PERF_LOCK_ID    "mpe_perf_lock"     // "MPE Perf Param Lock"  bool: presets do not change MPE Performance
#define MPC_MPE_PRESS_ON_ID     "mpe_press_on"      // "MPE Press On"         bool: pressure modulates the voice
#define MPC_MPE_SLIDE_ON_ID     "mpe_slide_on"      // "MPE Slide On"         bool: slide (CC74, timbre) modulates the voice
// MPE Performance, only when the plugin offers selectable destinations (MpeOptions::pressDestinations/slideDestinations)
#define MPC_MPE_PRESS_DEST_ID   "mpe_press_dest"    // "MPE Press Dest"       choice (the plugin's own list)
#define MPC_MPE_PRESS_DEPTH_ID  "mpe_press_depth"   // "MPE Press Depth"      float -100..100 %
#define MPC_MPE_SLIDE_DEST_ID   "mpe_slide_dest"    // "MPE Slide Dest"       choice (the plugin's own list)
#define MPC_MPE_SLIDE_DEPTH_ID  "mpe_slide_depth"   // "MPE Slide Depth"      float -100..100 %
// MPE Performance for plugins with an arpeggiator (MpeOptions::arp)
#define MPC_MPE_ARP_BEND_ID         "mpe_arp_bend_oct"     // "MPE Arp Bend to Oct"  choice: Off, 1 Oct Max, 2 Oct Max
#define MPC_MPE_ARP_PRESS_ON_ID     "mpe_arp_press_on"     // "MPE Arp Press On"     bool
#define MPC_MPE_ARP_PRESS_DEST_ID   "mpe_arp_press_dest"   // "MPE Arp Press Dest"   choice (the plugin's own list)
#define MPC_MPE_ARP_PRESS_DEPTH_ID  "mpe_arp_press_depth"  // "MPE Arp Press Depth"  float 0..100 %
#define MPC_MPE_ARP_SLIDE_ON_ID     "mpe_arp_slide_on"     // "MPE Arp Slide On"     bool
#define MPC_MPE_ARP_SLIDE_DEST_ID   "mpe_arp_slide_dest"   // "MPE Arp Slide Dest"   choice (the plugin's own list)
#define MPC_MPE_ARP_SLIDE_DEPTH_ID  "mpe_arp_slide_depth"  // "MPE Arp Slide Depth"  float 0..100 %

// ---------------------------------------------------------------------------
// The private VST2 extension (see the top of this file)
// ---------------------------------------------------------------------------

static constexpr int32_t kMpcMpeExtensionMagic = 0x4D504573;   // 'MPEs', the effVendorSpecific index
static constexpr int32_t kMpcMpeExtensionVersion = 1;
static constexpr const char* kMpcMpeCanDo = "mpcMPESettings";

enum MpcMpeOp : int32_t
{
    kMpcMpeGet = 1,   // ptr = MpcMpeSettingsData* (filled in by the plugin)
    kMpcMpeSet = 2    // ptr = const MpcMpeSettingsData*
};

enum MpcMpeChannelMode : int32_t
{
    kMpcMpeLowerZone = 0,
    kMpcMpeUpperZone = 1,
    kMpcMpeMultiChannel = 2   // treated as the Lower Zone
};

// Plain 32-bit fields only, so 32- and 64-bit hosts and plugins agree on the layout.
struct MpcMpeSettingsData
{
    int32_t structSize;         // sizeof(MpcMpeSettingsData); set by the caller. Smaller values are refused.
    int32_t version;            // kMpcMpeExtensionVersion (Get fills it in; Set accepts any version >= 1)
    int32_t enabled;            // 0 or 1
    int32_t channelMode;        // MpcMpeChannelMode
    int32_t firstNoteChannel;   // 0..15, used for the Upper Zone
    int32_t lastNoteChannel;    // 0..15, used for the Lower Zone (and Multi Channel)
    int32_t bendRange;          // per-note pitch bend range in semitones, 0..96 (clamped)
    int32_t reserved[9];        // zero
};

static_assert(sizeof(MpcMpeSettingsData) == 64, "MpcMpeSettingsData must stay 64 bytes");

// Conversions between the extension's channel numbers and MpeSettings (see CHANNEL NUMBERS above).
inline void mpeSettingsFromData(const MpcMpeSettingsData& d, MpeSettings& s)
{
    auto clampInt = [](int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); };
    s.enabled = d.enabled != 0;
    if (d.channelMode == kMpcMpeUpperZone)
    {
        s.zone = MpeZone::Upper;
        s.numChannels = clampInt(15 - d.firstNoteChannel, 1, MpeSettings::kMaxChannels);
    }
    else
    {
        s.zone = MpeZone::Lower;
        s.numChannels = clampInt(d.lastNoteChannel, 1, MpeSettings::kMaxChannels);
    }
    s.bendRange = clampInt(d.bendRange, 0, MpeSettings::kMaxBendRange);
}

inline void mpeSettingsToData(const MpeSettings& s, MpcMpeSettingsData& d)
{
    d.version = kMpcMpeExtensionVersion;
    d.enabled = s.enabled ? 1 : 0;
    d.channelMode = s.zone == MpeZone::Upper ? kMpcMpeUpperZone : kMpcMpeLowerZone;
    d.firstNoteChannel = s.firstNoteChannel();
    d.lastNoteChannel = s.lastNoteChannel();
    d.bendRange = s.bendRange;
    for (int32_t& r : d.reserved) r = 0;
}

} // namespace mpc

#endif // MPC_MPE_H
