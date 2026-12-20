// mock_alsa.cpp - a tiny in-process stand-in for libasound's sequencer, for testing Lanes' ALSA bridge on a computer
// without /dev/snd/seq. Implements only the calls Lanes and the test sequencer use. Build as libasound.so.2 and put
// its folder first in LD_LIBRARY_PATH.
#include <alsa/asoundlib.h>
#include <cerrno>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <sys/syscall.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {
struct Port { std::string name; unsigned caps; std::vector<std::pair<int, int>> subscribers; };
struct Client { int id; int tid = 0; std::string name; std::vector<Port> ports; std::deque<snd_seq_event_t> queue; snd_seq_event_t current; };
std::mutex gMutex;
std::map<int, Client*> gClients;
int gNextId = 128;
struct CInfo { int client; std::string name; int pid; };
struct PInfo { int client; int port; unsigned caps; };
}

extern "C" {
int snd_seq_open(snd_seq_t** handle, const char*, int, int)
{
    std::lock_guard<std::mutex> lk(gMutex);
    Client* c = new Client();
    c->id = gNextId++;
    c->tid = (int)syscall(SYS_gettid);   // like the kernel: the id of the THREAD that opened the client
    c->name = "Client-" + std::to_string(c->id);
    gClients[c->id] = c;
    *handle = reinterpret_cast<snd_seq_t*>(c);
    return 0;
}
int snd_seq_close(snd_seq_t* h)
{
    std::lock_guard<std::mutex> lk(gMutex);
    Client* c = reinterpret_cast<Client*>(h);
    gClients.erase(c->id);
    for (auto& kv : gClients)
        for (Port& p : kv.second->ports)
            for (size_t i = 0; i < p.subscribers.size();)
                if (p.subscribers[i].first == c->id) p.subscribers.erase(p.subscribers.begin() + (long)i); else ++i;
    delete c;
    return 0;
}
int snd_seq_set_client_name(snd_seq_t* h, const char* n) { std::lock_guard<std::mutex> lk(gMutex); reinterpret_cast<Client*>(h)->name = n; return 0; }
int snd_seq_create_simple_port(snd_seq_t* h, const char* n, unsigned caps, unsigned)
{
    std::lock_guard<std::mutex> lk(gMutex);
    Client* c = reinterpret_cast<Client*>(h);
    c->ports.push_back(Port{n, caps, {}});
    return (int)c->ports.size() - 1;
}
int snd_seq_client_id(snd_seq_t* h) { return reinterpret_cast<Client*>(h)->id; }
int snd_seq_nonblock(snd_seq_t*, int) { return 0; }
int snd_seq_connect_from(snd_seq_t* h, int myPort, int srcClient, int srcPort)
{
    std::lock_guard<std::mutex> lk(gMutex);
    auto it = gClients.find(srcClient);
    if (it == gClients.end() || srcPort < 0 || srcPort >= (int)it->second->ports.size()) return -EINVAL;
    it->second->ports[(size_t)srcPort].subscribers.push_back({reinterpret_cast<Client*>(h)->id, myPort});
    return 0;
}
int snd_seq_event_output_direct(snd_seq_t* h, snd_seq_event_t* ev)
{
    std::lock_guard<std::mutex> lk(gMutex);
    Client* c = reinterpret_cast<Client*>(h);
    if (ev->source.port >= c->ports.size()) return -EINVAL;
    for (auto& sub : c->ports[ev->source.port].subscribers)
    {
        auto it = gClients.find(sub.first);
        if (it == gClients.end()) continue;
        snd_seq_event_t copy = *ev;
        copy.source.client = (unsigned char)c->id;
        copy.dest.client = (unsigned char)sub.first; copy.dest.port = (unsigned char)sub.second;
        it->second->queue.push_back(copy);
    }
    return (int)sizeof(*ev);
}
// Buffered output (what Acid uses): delivered at once, which is what a drained buffer does.
int snd_seq_event_output(snd_seq_t* h, snd_seq_event_t* ev) { return snd_seq_event_output_direct(h, ev); }
int snd_seq_drain_output(snd_seq_t*) { return 0; }
int snd_seq_set_client_pool_output(snd_seq_t*, size_t) { return 0; }
int snd_seq_event_input(snd_seq_t* h, snd_seq_event_t** ev)
{
    std::lock_guard<std::mutex> lk(gMutex);
    Client* c = reinterpret_cast<Client*>(h);
    if (c->queue.empty()) { *ev = nullptr; return -EAGAIN; }
    c->current = c->queue.front(); c->queue.pop_front();
    *ev = &c->current;
    return (int)c->queue.size();
}
int snd_seq_client_info_malloc(snd_seq_client_info_t** p) { *p = reinterpret_cast<snd_seq_client_info_t*>(new CInfo{-1, "", 0}); return 0; }
void snd_seq_client_info_free(snd_seq_client_info_t* p) { delete reinterpret_cast<CInfo*>(p); }
void snd_seq_client_info_set_client(snd_seq_client_info_t* p, int c) { reinterpret_cast<CInfo*>(p)->client = c; }
int snd_seq_client_info_get_client(const snd_seq_client_info_t* p) { return reinterpret_cast<const CInfo*>(p)->client; }
const char* snd_seq_client_info_get_name(snd_seq_client_info_t* p) { return reinterpret_cast<CInfo*>(p)->name.c_str(); }
int snd_seq_client_info_get_pid(const snd_seq_client_info_t* p) { return reinterpret_cast<const CInfo*>(p)->pid; }
int snd_seq_query_next_client(snd_seq_t*, snd_seq_client_info_t* p)
{
    std::lock_guard<std::mutex> lk(gMutex);
    CInfo* ci = reinterpret_cast<CInfo*>(p);
    auto it = gClients.upper_bound(ci->client);
    if (it == gClients.end()) return -ENOENT;
    ci->client = it->first; ci->name = it->second->name; ci->pid = it->second->tid;
    return 0;
}
int snd_seq_port_info_malloc(snd_seq_port_info_t** p) { *p = reinterpret_cast<snd_seq_port_info_t*>(new PInfo{0, -1, 0}); return 0; }
void snd_seq_port_info_free(snd_seq_port_info_t* p) { delete reinterpret_cast<PInfo*>(p); }
void snd_seq_port_info_set_client(snd_seq_port_info_t* p, int c) { reinterpret_cast<PInfo*>(p)->client = c; }
void snd_seq_port_info_set_port(snd_seq_port_info_t* p, int port) { reinterpret_cast<PInfo*>(p)->port = port; }
int snd_seq_port_info_get_port(const snd_seq_port_info_t* p) { return reinterpret_cast<const PInfo*>(p)->port; }
unsigned int snd_seq_port_info_get_capability(const snd_seq_port_info_t* p) { return reinterpret_cast<const PInfo*>(p)->caps; }
int snd_seq_query_next_port(snd_seq_t*, snd_seq_port_info_t* p)
{
    std::lock_guard<std::mutex> lk(gMutex);
    PInfo* pi = reinterpret_cast<PInfo*>(p);
    auto it = gClients.find(pi->client);
    if (it == gClients.end()) return -ENOENT;
    const int next = pi->port + 1;
    if (next >= (int)it->second->ports.size()) return -ENOENT;
    pi->port = next; pi->caps = it->second->ports[(size_t)next].caps;
    return 0;
}
}
