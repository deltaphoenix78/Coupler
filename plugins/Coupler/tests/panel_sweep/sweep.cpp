#include "rack.inc"
#include <fstream>
#include <map>
#include <sstream>
// sweep <coupler.so> <plugin name> <used params file>
int main(int argc, char** argv)
{
    void* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!lib) { std::printf("cannot load %s\n", dlerror()); return 2; }
    std::vector<int> used;
    { std::ifstream f(argv[3]); int n; while (f >> n) used.push_back(n); }
    Rack rack(lib);
    if (!rack.choose("Sequencer", argv[2], 64)) { std::printf("RESULT pick-failed\n"); return 1; }
    std::this_thread::sleep_for(std::chrono::milliseconds(4600));
    rack.refreshNames();
    std::map<int, int> hostOf;   // plugin param -> Coupler param
    for (int i = 0; i < rack.numParams; ++i)
    {
        const std::string& n = rack.names[(size_t)i];
        if (n.size() > 1 && n[0] == 'X' && std::isdigit((unsigned char)n[1])) hostOf[std::atoi(n.c_str() + 1)] = i;
    }
    int missing = 0, wrong = 0, firstMissing = -1;
    for (int n : used)
    {
        auto it = hostOf.find(n);
        if (it == hostOf.end()) { if (firstMissing < 0) firstMissing = n; ++missing; continue; }
        const float x = 0.1f + (float)(n % 80) / 100.0f;
        rack.fx->setParameter(rack.fx, it->second, x);
    }
    rack.render(0.05);
    for (int n : used)
    {
        auto it = hostOf.find(n);
        if (it == hostOf.end()) continue;
        const float x = 0.1f + (float)(n % 80) / 100.0f;
        const float got = (float)std::atof(rack.display(it->second).c_str());
        if (std::fabs(got - x) > 0.002f) ++wrong;
    }
    std::printf("RESULT used=%zu mapped=%zu missing=%d (first %d) wrong=%d\n", used.size(), used.size() - missing, missing, firstMissing, wrong);
    return 0;
}
