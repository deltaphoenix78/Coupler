// alsa_bridge.h - catch MIDI that hosted sequencers send on their own ALSA ports.
//
// Why: the MPC discards a plugin's VST MIDI output, so many community sequencers (Euclid, STROBE, Sixteen04,
// piClideaN...) open their own ALSA sequencer client and port ("STROBE" / "MIDI Out") and send notes there instead.
// The MPC sees that port as a MIDI input, which is how a sequencer on one track can play another track.
//
// Inside Coupler the sequencer is our guest, so Coupler opens its own ALSA client with an input port, finds the client
// that a hosted plugin opened, subscribes to its output ports, and hands the notes to the slot as if the plugin had
// sent them through VST. Nothing changes for the plugin.
//
// How a hosted plugin's ALSA client is recognised (checked every 200 ms on the bridge thread):
//   * it did not exist when the plugin was loaded (a baseline is taken first),
//   * it lives in this process (libasound reports the opening thread; any thread of ours counts),
//   * and its name contains the plugin's name, or it appeared within 10 s of the plugin being loaded.
//
// Threads: every libasound call happens on the bridge's own thread. Events go to the audio thread through one
// single-producer / single-consumer ring per slot. libasound is loaded at run time (dlopen), like the sequencers do,
// so Coupler still loads where there is no ALSA; the bridge is then simply off.

#ifndef LANES_ALSA_BRIDGE_H
#define LANES_ALSA_BRIDGE_H

#include "mpc_plugin.h"
#include "log_file.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__)
  #include <dlfcn.h>
  #include <errno.h>
  #include <unistd.h>
#endif

namespace lanes {

// ----- the parts of the ALSA sequencer ABI we use (stable since alsa-lib 1.0; checked against 1.2.11) -------------
struct SeqAddr { uint8_t client, port; };
struct SeqEvent                 // snd_seq_event_t, 28 bytes
{
    uint8_t type, flags, tag, queue;
    uint32_t time[2];
    SeqAddr source, dest;
    union
    {
        struct { uint8_t channel, note, velocity, offVelocity; uint32_t duration; } note;
        struct { uint8_t channel, unused[3]; uint32_t param; int32_t value; } control;
        uint8_t raw[12];
    } data;
};
static_assert(sizeof(SeqEvent) == 28, "snd_seq_event_t layout");

enum : int
{
    kSeqOpenOutput = 1, kSeqOpenInput = 2, kSeqOpenDuplex = 3,
    kSeqQueueDirect = 253, kSeqAddressSubscribers = 254, kSeqAddressUnknown = 253,
    kSeqEvNote = 5, kSeqEvNoteOn = 6, kSeqEvNoteOff = 7, kSeqEvKeyPress = 8,
    kSeqEvController = 10, kSeqEvPgmChange = 11, kSeqEvChanPress = 12, kSeqEvPitchBend = 13,
    kSeqCapRead = 1 << 0, kSeqCapWrite = 1 << 1, kSeqCapSubsRead = 1 << 5, kSeqCapSubsWrite = 1 << 6,
    kSeqTypeMidiGeneric = 1 << 1, kSeqTypeApplication = 1 << 20
};

// A lock-free single-producer / single-consumer queue of MIDI events.
class MidiRing
{
public:
    bool push(const mpc::MidiEvent& e)
    {
        const uint32_t h = head_.load(std::memory_order_relaxed);
        const uint32_t next = (h + 1) & (kSize - 1);
        if (next == tail_.load(std::memory_order_acquire)) return false;   // full: drop
        buf_[h] = e;
        head_.store(next, std::memory_order_release);
        return true;
    }
    bool pop(mpc::MidiEvent& e)
    {
        const uint32_t t = tail_.load(std::memory_order_relaxed);
        if (t == head_.load(std::memory_order_acquire)) return false;
        e = buf_[t];
        tail_.store((t + 1) & (kSize - 1), std::memory_order_release);
        return true;
    }
private:
    static constexpr uint32_t kSize = 1024;
    mpc::MidiEvent buf_[kSize];
    std::atomic<uint32_t> head_{0}, tail_{0};
};

class AlsaBridge
{
public:
    static constexpr int kMaxSlots = 8;

    AlsaBridge() { for (auto& c : clientSlot_) c.store(-1); }
    ~AlsaBridge() { stop(); }

    // Start the bridge thread (call once, not from the audio thread). Returns false if ALSA is not available.
    bool start(const char* clientName)
    {
#if defined(__linux__)
        if (thread_.joinable()) return available_.load();
        name_ = clientName;
        running_.store(true);
        thread_ = std::thread([this] { run(); });
        return true;
#else
        (void)clientName;
        return false;
#endif
    }

    void stop()
    {
        running_.store(false);
        if (thread_.joinable()) thread_.join();
    }

    bool available() const { return available_.load(); }

    // A slot is about to load a plugin: remember which ALSA clients exist now. Blocks briefly (up to ~0.5 s) for
    // the bridge thread to take the snapshot. Not from the audio thread.
    void beforeLoad(int slot)
    {
        if (!available_.load() || slot < 0 || slot >= kMaxSlots) return;
        std::unique_lock<std::mutex> lk(mutex_);
        const uint64_t want = ++snapshotRequested_;
        lk.unlock();
        for (int i = 0; i < 100 && snapshotDone_.load() < want; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        (void)slot;
    }

    // A slot now holds a plugin called `pluginName` (or nothing, when empty). Not from the audio thread.
    void setSlot(int slot, const std::string& pluginName)
    {
        if (slot < 0 || slot >= kMaxSlots) return;
        std::lock_guard<std::mutex> lk(mutex_);
        Watch& w = watches_[slot];
        w.name = lower(pluginName);
        w.active = !pluginName.empty();
        w.since = std::chrono::steady_clock::now();
        w.baseline = lastSnapshot_;
        w.forget = true;   // the bridge thread drops this slot's old clients
    }

    // Audio thread: send an event out of Coupler's own "Seq Out" port (the sequencer's notes, so the MPC can record
    // them as a track's MIDI). Dropped if the queue is full or ALSA is not there.
    void send(const mpc::MidiEvent& e) { if (available_.load(std::memory_order_relaxed)) outRing_.push(e); }

    // How many subscribers read Coupler Seq Out (the MPC, once its input is enabled); -1 if unknown.
    int outListeners() const { return outListeners_.load(std::memory_order_relaxed); }

    // Audio thread: the events received for a slot since the last call.
    bool pop(int slot, mpc::MidiEvent& e) { return slot >= 0 && slot < kMaxSlots && rings_[slot].pop(e); }

    // For tests and the README: how many ALSA clients are linked to a slot right now.
    int linkedClients(int slot) const
    {
        int n = 0;
        for (const auto& c : clientSlot_) if (c.load() == slot) ++n;
        return n;
    }

private:
    struct Watch
    {
        bool active = false;
        bool forget = false;
        std::string name;
        std::chrono::steady_clock::time_point since;
        std::vector<int> baseline;
    };

    static std::string lower(std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c); return s; }

#if defined(__linux__)
    // libasound entry points (resolved with dlsym)
    typedef void snd_seq_t;
    int  (*f_open)(snd_seq_t**, const char*, int, int) = nullptr;
    int  (*f_close)(snd_seq_t*) = nullptr;
    int  (*f_setName)(snd_seq_t*, const char*) = nullptr;
    int  (*f_createPort)(snd_seq_t*, const char*, unsigned, unsigned) = nullptr;
    int  (*f_clientId)(snd_seq_t*) = nullptr;
    int  (*f_nonblock)(snd_seq_t*, int) = nullptr;
    int  (*f_input)(snd_seq_t*, SeqEvent**) = nullptr;
    int  (*f_connectFrom)(snd_seq_t*, int, int, int) = nullptr;
    int  (*f_ciMalloc)(void**) = nullptr;
    void (*f_ciFree)(void*) = nullptr;
    void (*f_ciSetClient)(void*, int) = nullptr;
    int  (*f_ciGetClient)(const void*) = nullptr;
    const char* (*f_ciGetName)(void*) = nullptr;
    int  (*f_ciGetPid)(const void*) = nullptr;           // optional (alsa-lib 1.2.4+)
    int  (*f_queryNextClient)(snd_seq_t*, void*) = nullptr;
    int  (*f_piMalloc)(void**) = nullptr;
    void (*f_piFree)(void*) = nullptr;
    void (*f_piSetClient)(void*, int) = nullptr;
    void (*f_piSetPort)(void*, int) = nullptr;
    int  (*f_piGetPort)(const void*) = nullptr;
    unsigned (*f_piGetCapability)(const void*) = nullptr;
    int  (*f_queryNextPort)(snd_seq_t*, void*) = nullptr;
    int  (*f_outputDirect)(snd_seq_t*, SeqEvent*) = nullptr;   // optional: no Seq Out without it
    int  (*f_getPortInfo)(snd_seq_t*, int, void*) = nullptr;   // optional: Seq Out status
    int  (*f_piGetReadUse)(const void*) = nullptr;             // optional

    template <typename F> bool sym(void* lib, F& f, const char* n) { f = reinterpret_cast<F>(dlsym(lib, n)); return f != nullptr; }

    bool openAlsa()
    {
        lib_ = dlopen("libasound.so.2", RTLD_NOW | RTLD_LOCAL);
        if (!lib_) return false;
        bool ok = sym(lib_, f_open, "snd_seq_open") && sym(lib_, f_close, "snd_seq_close")
               && sym(lib_, f_setName, "snd_seq_set_client_name") && sym(lib_, f_createPort, "snd_seq_create_simple_port")
               && sym(lib_, f_clientId, "snd_seq_client_id") && sym(lib_, f_nonblock, "snd_seq_nonblock")
               && sym(lib_, f_input, "snd_seq_event_input") && sym(lib_, f_connectFrom, "snd_seq_connect_from")
               && sym(lib_, f_ciMalloc, "snd_seq_client_info_malloc") && sym(lib_, f_ciFree, "snd_seq_client_info_free")
               && sym(lib_, f_ciSetClient, "snd_seq_client_info_set_client") && sym(lib_, f_ciGetClient, "snd_seq_client_info_get_client")
               && sym(lib_, f_ciGetName, "snd_seq_client_info_get_name") && sym(lib_, f_queryNextClient, "snd_seq_query_next_client")
               && sym(lib_, f_piMalloc, "snd_seq_port_info_malloc") && sym(lib_, f_piFree, "snd_seq_port_info_free")
               && sym(lib_, f_piSetClient, "snd_seq_port_info_set_client") && sym(lib_, f_piSetPort, "snd_seq_port_info_set_port")
               && sym(lib_, f_piGetPort, "snd_seq_port_info_get_port") && sym(lib_, f_piGetCapability, "snd_seq_port_info_get_capability")
               && sym(lib_, f_queryNextPort, "snd_seq_query_next_port");
        sym(lib_, f_ciGetPid, "snd_seq_client_info_get_pid");   // optional
        sym(lib_, f_outputDirect, "snd_seq_event_output_direct");   // optional
        sym(lib_, f_getPortInfo, "snd_seq_get_port_info");           // optional
        sym(lib_, f_piGetReadUse, "snd_seq_port_info_get_read_use"); // optional
        if (!ok) return false;
        if (f_open(&seq_, "default", f_outputDirect ? kSeqOpenDuplex : kSeqOpenInput, 0) < 0) { seq_ = nullptr; return false; }
        f_setName(seq_, name_.c_str());
        port_ = f_createPort(seq_, "In", kSeqCapWrite | kSeqCapSubsWrite, kSeqTypeMidiGeneric | kSeqTypeApplication);
        if (port_ < 0) return false;
        // "Seq Out": the MPC lists it as a MIDI input ("Coupler Seq Out"), so a track can record the sequencer
        if (f_outputDirect)
            outPort_ = f_createPort(seq_, "Seq Out", kSeqCapRead | kSeqCapSubsRead, kSeqTypeMidiGeneric | kSeqTypeApplication);
        myClient_ = f_clientId(seq_);
        f_nonblock(seq_, 1);
        return true;
    }

    struct ClientInfo { int id; int pid; std::string name; };

    std::vector<ClientInfo> listClients()
    {
        std::vector<ClientInfo> out;
        void* ci = nullptr;
        if (f_ciMalloc(&ci) < 0 || !ci) return out;
        f_ciSetClient(ci, -1);
        while (f_queryNextClient(seq_, ci) >= 0)
        {
            ClientInfo c;
            c.id = f_ciGetClient(ci);
            c.pid = f_ciGetPid ? f_ciGetPid(ci) : -1;
            const char* n = f_ciGetName(ci);
            c.name = n ? n : "";
            out.push_back(c);
        }
        f_ciFree(ci);
        return out;
    }

    void subscribeAll(int client)
    {
        void* pi = nullptr;
        if (f_piMalloc(&pi) < 0 || !pi) return;
        f_piSetClient(pi, client);
        f_piSetPort(pi, -1);
        while (f_queryNextPort(seq_, pi) >= 0)
        {
            const unsigned cap = f_piGetCapability(pi);
            if ((cap & kSeqCapRead) && (cap & kSeqCapSubsRead)) f_connectFrom(seq_, port_, client, f_piGetPort(pi));
        }
        f_piFree(pi);
    }

    // The kernel reports the id of the THREAD that opened a client, not the process id (plugins open their port from
    // whatever thread constructs them, here Coupler's loader thread). So a client is ours when that id is the process
    // or one of its threads; a thread that has exited since can no longer be checked, and is accepted.
    static bool ourThread(int id, int myPid)
    {
        if (id == myPid) return true;
        char path[64];
        std::snprintf(path, sizeof path, "/proc/self/task/%d", id);
        if (access(path, F_OK) == 0) return true;
        std::snprintf(path, sizeof path, "/proc/%d/status", id);
        FILE* f = std::fopen(path, "r");
        if (!f) return true;                     // gone: can't tell, let the name and timing rules decide
        char line[128]; int tgid = -1;
        while (std::fgets(line, sizeof line, f)) if (std::sscanf(line, "Tgid: %d", &tgid) == 1) break;
        std::fclose(f);
        return tgid < 0 || tgid == myPid;
    }

    void scan()
    {
        const std::vector<ClientInfo> clients = listClients();
        const int myPid = (int)getpid();
        std::lock_guard<std::mutex> lk(mutex_);
        // forget the clients of slots that changed, and of clients that are gone
        for (int s = 0; s < kMaxSlots; ++s)
            if (watches_[s].forget)
            {
                for (auto& c : clientSlot_) if (c.load() == s) c.store(-1);
                watches_[s].forget = false;
            }
        for (int id = 0; id < 256; ++id)
        {
            if (clientSlot_[id].load() < 0) continue;
            bool alive = false;
            for (const ClientInfo& c : clients) if (c.id == id) { alive = true; break; }
            if (!alive) clientSlot_[id].store(-1);
        }
        // link new clients to slots
        const auto now = std::chrono::steady_clock::now();
        for (const ClientInfo& c : clients)
        {
            if (c.id == myClient_ || c.id < 0 || c.id > 255 || clientSlot_[c.id].load() >= 0) continue;
            if (c.name == name_) continue;   // another Coupler in this MPC: never take its Seq Out as a sequencer
            if (c.pid > 0 && !ourThread(c.pid, myPid)) continue;        // another program
            const std::string cname = lower(c.name);
            int best = -1;
            for (int s = 0; s < kMaxSlots && best < 0; ++s)            // 1. a name match
            {
                const Watch& w = watches_[s];
                if (!w.active || w.name.empty() || inList(w.baseline, c.id)) continue;
                if (cname.find(w.name) != std::string::npos || w.name.find(cname) != std::string::npos) best = s;
            }
            if (best < 0)                                               // 2. the slot loaded most recently, within 10 s
            {
                auto newest = std::chrono::steady_clock::time_point::min();
                for (int s = 0; s < kMaxSlots; ++s)
                {
                    const Watch& w = watches_[s];
                    if (!w.active || inList(w.baseline, c.id) || now - w.since > std::chrono::seconds(10)) continue;
                    if (w.since > newest) { newest = w.since; best = s; }
                }
            }
            if (best < 0) continue;
            clientSlot_[c.id].store(best);
            subscribeAll(c.id);
            lanes::clog("Coupler: listening to ALSA client %d \"%s\" for slot %d", c.id, c.name.c_str(), best);
        }
    }

    static bool inList(const std::vector<int>& v, int x) { for (int i : v) if (i == x) return true; return false; }

    void takeSnapshot()
    {
        std::vector<int> ids;
        for (const ClientInfo& c : listClients()) ids.push_back(c.id);
        std::lock_guard<std::mutex> lk(mutex_);
        lastSnapshot_ = ids;
    }

    void readEvents()
    {
        SeqEvent* ev = nullptr;
        for (int guard = 0; guard < 4096; ++guard)
        {
            const int r = f_input(seq_, &ev);
            if (r < 0 || !ev) break;   // -EAGAIN: nothing more (or an overrun: carry on next time)
            const int slot = clientSlot_[ev->source.client].load(std::memory_order_acquire);
            if (slot < 0 || slot >= kMaxSlots) continue;
            mpc::MidiEvent e;
            e.sampleOffset = 0;
            e.size = 3;
            const uint8_t ch = ev->data.note.channel & 15;
            switch (ev->type)
            {
                case kSeqEvNote:   // a note with a duration: treat as note-on (the sender's queue sends the off)
                case kSeqEvNoteOn:
                    e.data[0] = (uint8_t)(0x90 | ch); e.data[1] = ev->data.note.note & 127; e.data[2] = ev->data.note.velocity & 127; break;
                case kSeqEvNoteOff:
                    e.data[0] = (uint8_t)(0x80 | ch); e.data[1] = ev->data.note.note & 127; e.data[2] = ev->data.note.offVelocity & 127; break;
                case kSeqEvKeyPress:
                    e.data[0] = (uint8_t)(0xA0 | ch); e.data[1] = ev->data.note.note & 127; e.data[2] = ev->data.note.velocity & 127; break;
                case kSeqEvController:
                    e.data[0] = (uint8_t)(0xB0 | (ev->data.control.channel & 15)); e.data[1] = (uint8_t)(ev->data.control.param & 127);
                    e.data[2] = (uint8_t)(ev->data.control.value & 127); break;
                case kSeqEvPgmChange:
                    e.data[0] = (uint8_t)(0xC0 | (ev->data.control.channel & 15)); e.data[1] = (uint8_t)(ev->data.control.value & 127);
                    e.data[2] = 0; e.size = 2; break;
                case kSeqEvChanPress:
                    e.data[0] = (uint8_t)(0xD0 | (ev->data.control.channel & 15)); e.data[1] = (uint8_t)(ev->data.control.value & 127);
                    e.data[2] = 0; e.size = 2; break;
                case kSeqEvPitchBend:
                {
                    const int v = mpc::clamp(ev->data.control.value + 8192, 0, 16383);
                    e.data[0] = (uint8_t)(0xE0 | (ev->data.control.channel & 15)); e.data[1] = (uint8_t)(v & 127); e.data[2] = (uint8_t)(v >> 7);
                    break;
                }
                default: continue;
            }
            rings_[slot].push(e);
        }
    }

    void updateListeners()
    {
        if (outPort_ < 0 || !f_getPortInfo || !f_piGetReadUse) { outListeners_.store(-1); return; }
        void* pi = nullptr;
        if (f_piMalloc(&pi) < 0 || !pi) return;
        if (f_getPortInfo(seq_, outPort_, pi) >= 0) outListeners_.store(f_piGetReadUse(pi));
        f_piFree(pi);
    }

    // Send what the audio thread queued, straight to whoever subscribed to Seq Out (the MPC).
    void writeEvents()
    {
        mpc::MidiEvent e;
        while (outRing_.pop(e))
        {
            if (outPort_ < 0 || !f_outputDirect) continue;
            SeqEvent ev;
            std::memset(&ev, 0, sizeof ev);
            ev.queue = (uint8_t)kSeqQueueDirect;
            ev.source.port = (uint8_t)outPort_;
            ev.dest.client = (uint8_t)kSeqAddressSubscribers;
            ev.dest.port = (uint8_t)kSeqAddressUnknown;
            const uint8_t hi = e.data[0] & 0xF0, ch = e.data[0] & 0x0F;
            switch (hi)
            {
                case 0x90: ev.type = e.data[2] ? kSeqEvNoteOn : kSeqEvNoteOff; ev.data.note.channel = ch; ev.data.note.note = e.data[1]; ev.data.note.velocity = e.data[2]; break;
                case 0x80: ev.type = kSeqEvNoteOff; ev.data.note.channel = ch; ev.data.note.note = e.data[1]; ev.data.note.velocity = e.data[2]; break;
                case 0xA0: ev.type = kSeqEvKeyPress; ev.data.note.channel = ch; ev.data.note.note = e.data[1]; ev.data.note.velocity = e.data[2]; break;
                case 0xB0: ev.type = kSeqEvController; ev.data.control.channel = ch; ev.data.control.param = e.data[1]; ev.data.control.value = e.data[2]; break;
                case 0xC0: ev.type = kSeqEvPgmChange; ev.data.control.channel = ch; ev.data.control.value = e.data[1]; break;
                case 0xD0: ev.type = kSeqEvChanPress; ev.data.control.channel = ch; ev.data.control.value = e.data[1]; break;
                case 0xE0: ev.type = kSeqEvPitchBend; ev.data.control.channel = ch; ev.data.control.value = ((int)e.data[2] << 7 | e.data[1]) - 8192; break;
                default: continue;
            }
            f_outputDirect(seq_, &ev);
        }
    }

    void run()
    {
        if (!openAlsa())
        {
            lanes::clog("Coupler: ALSA sequencer not available; sequencers that use their own MIDI port will not reach the sound source");
            available_.store(false);
            if (seq_ && f_close) f_close(seq_);
            seq_ = nullptr;
            return;
        }
        available_.store(true);
        takeSnapshot();
        auto lastScan = std::chrono::steady_clock::now();
        while (running_.load())
        {
            {
                std::unique_lock<std::mutex> lk(mutex_);
                const uint64_t req = snapshotRequested_;
                lk.unlock();
                if (snapshotDone_.load() < req) { takeSnapshot(); snapshotDone_.store(req); }
            }
            readEvents();
            writeEvents();
            const auto now = std::chrono::steady_clock::now();
            if (now - lastScan > std::chrono::milliseconds(200)) { scan(); updateListeners(); lastScan = now; }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        f_close(seq_);
        seq_ = nullptr;
        // libasound stays loaded: hosted plugins may still use it, and unloading it gains nothing
    }

    void* lib_ = nullptr;
    snd_seq_t* seq_ = nullptr;
    int port_ = -1;
    int outPort_ = -1;
    int myClient_ = -1;
#endif

    std::string name_;
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> available_{false};
    std::mutex mutex_;
    Watch watches_[kMaxSlots];
    std::vector<int> lastSnapshot_;
    uint64_t snapshotRequested_ = 0;
    std::atomic<uint64_t> snapshotDone_{0};
    std::atomic<int> clientSlot_[256];
    MidiRing rings_[kMaxSlots];
    MidiRing outRing_;   // audio thread -> Seq Out
    std::atomic<int> outListeners_{-1};
};

} // namespace lanes

#endif
