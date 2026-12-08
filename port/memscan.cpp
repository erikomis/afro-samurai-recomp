/* AFRO_MEMSCAN=<dir>: a guest-memory scanner for finding where the title
 * keeps a value (the player's health, a timer), the way a trainer does. A
 * development tool: nothing runs unless the variable is set.
 *
 * A thread reads one command line at a time from <dir>/cmd (the file is
 * removed when the command is done) and appends its answer to <dir>/out.txt,
 * ending with "done <command>":
 *
 *   snap                  copy every resident guest page below VRAM
 *   f <op>                keep the 4-byte-aligned words whose big-endian FLOAT
 *                         went dec / inc / eq / ne since the snapshot (first
 *                         filter) or since the last filter; both values must
 *                         be finite and under 1e7 in size
 *   i <op>                the same for big-endian signed 32-bit integers
 *   list [n]              up to n candidates (200): address, float, integer,
 *                         and the snapshot's value both ways
 *   peek <ea> [words]     words at ea (16), as hex, float and integer
 *   poke <ea> <float>     write a float once
 *   pokei <ea> <int>      write an integer once
 *   freeze <ea> <float>   write it every 10 ms until "unfreeze" (up to 32)
 *   unfreeze
 *   ptr <ea> [back]       every word that holds an address in [ea-back, ea]
 *                         (back 0x2000): who points at this object
 *   count                 how many candidates are left
 *   obj <vtable> [words]  the objects whose first word is that vtable (a
 *                         class's live instances), each with its first
 *                         [words] words (64)
 *   objp <vtable> <off> [words]  for each such object, the one its word at
 *                         +off points to, with its first [words] words (32)
 *   str <text>          every copy of an ASCII string (no spaces): where a
 *                         level path or a name lives (64 at most)
 */
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <pthread.h>
#include <unistd.h>

extern uint8_t* vm_base;

namespace {
const uint32_t kLimit = 0xC0000000u;          /* VRAM and above: not scanned */
const size_t   kPage  = 16384;
struct Snap { uint32_t ea; std::vector<uint8_t> bytes; };
struct Cand { uint32_t ea; uint32_t last; uint32_t first; };   /* first: the snapshot's value */
std::vector<Snap> s_snap;
std::vector<Cand> s_cand;
bool s_have_cand = false;
struct Freeze { uint32_t ea; uint32_t be; };
std::vector<Freeze> s_freeze;
std::string s_dir;

inline uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
inline void wr32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
inline float as_f(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
inline uint32_t f_bits(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
inline bool sane(float f) { return std::isfinite(f) && std::fabs(f) < 1.0e7f; }

/* Every page of [0, kLimit) that holds something. The arena is one lazily
 * backed mapping, so a page the title never touched reads as zeros without
 * costing memory; mincore is no use here, it calls a compressed page absent
 * and on a loaded Mac that was most of the title's heap. */
template <class F> void for_resident(F f)
{
    for (uint64_t ea = 0x10000; ea < kLimit; ea += kPage) {
        const uint8_t* p = vm_base + ea;
        bool any = false;
        for (size_t i = 0; i < kPage && !any; i += 64) {
            uint64_t w[8]; memcpy(w, p + i, 64);
            any = (w[0] | w[1] | w[2] | w[3] | w[4] | w[5] | w[6] | w[7]) != 0;
        }
        if (any) f((uint32_t)ea);
    }
}

bool test(const char* op, bool is_int, uint32_t was, uint32_t now)
{
    if (is_int) {
        const int32_t a = (int32_t)was, b = (int32_t)now;
        return !strcmp(op, "dec") ? b < a : !strcmp(op, "inc") ? b > a : !strcmp(op, "eq") ? b == a : b != a;
    }
    const float a = as_f(was), b = as_f(now);
    if (!sane(a) || !sane(b)) return false;
    return !strcmp(op, "dec") ? b < a : !strcmp(op, "inc") ? b > a : !strcmp(op, "eq") ? b == a : b != a;
}

void run(const char* line, FILE* out)
{
    char cmd[32] = "", a1[64] = "", a2[64] = "";
    sscanf(line, "%31s %63s %63s", cmd, a1, a2);
    if (!strcmp(cmd, "snap")) {
        s_snap.clear(); s_cand.clear(); s_have_cand = false;
        size_t bytes = 0;
        for_resident([&](uint32_t ea) {
            const uint8_t* p = vm_base + ea;
            bool any = false;
            for (size_t i = 0; i < kPage && !any; i += 8) { uint64_t w; memcpy(&w, p + i, 8); any = w != 0; }
            if (!any) return;
            Snap s; s.ea = ea; s.bytes.assign(p, p + kPage);
            s_snap.push_back(std::move(s)); bytes += kPage;
        });
        fprintf(out, "snapshot: %zu pages, %zu MB\n", s_snap.size(), bytes >> 20);
    } else if (!strcmp(cmd, "f") || !strcmp(cmd, "i")) {
        const bool is_int = cmd[0] == 'i';
        if (!s_have_cand) {
            for (const Snap& s : s_snap) {
                const uint8_t* now = vm_base + s.ea;
                for (size_t i = 0; i < kPage; i += 4) {
                    const uint32_t was = be32(&s.bytes[i]), cur = be32(now + i);
                    if (was == cur && strcmp(a1, "eq")) continue;
                    /* "eq" first would keep nearly every word: only values
                     * that look like a quantity (0.001 .. 100000, or 1 ..
                     * 100000 as an integer) start a set that way. */
                    if (was == cur) {
                        if (is_int ? !((int32_t)was >= 1 && (int32_t)was <= 100000)
                                   : !(as_f(was) >= 0.001f && as_f(was) <= 100000.0f)) continue;
                    }
                    if (test(a1, is_int, was, cur)) s_cand.push_back({ (uint32_t)(s.ea + i), cur, was });
                }
            }
            s_have_cand = true;
            s_snap.clear(); s_snap.shrink_to_fit();
        } else {
            size_t k = 0;
            for (size_t n = 0; n < s_cand.size(); n++) {
                const uint32_t cur = be32(vm_base + s_cand[n].ea);
                if (test(a1, is_int, s_cand[n].last, cur)) { s_cand[k].ea = s_cand[n].ea; s_cand[k].first = s_cand[n].first; s_cand[k].last = cur; k++; }
            }
            s_cand.resize(k);
        }
        fprintf(out, "candidates: %zu\n", s_cand.size());
    } else if (!strcmp(cmd, "count")) {
        fprintf(out, "candidates: %zu\n", s_cand.size());
    } else if (!strcmp(cmd, "list")) {
        size_t n = a1[0] ? (size_t)atol(a1) : 200;
        for (size_t k = 0; k < s_cand.size() && k < n; k++) {
            const uint32_t v = be32(vm_base + s_cand[k].ea);
            fprintf(out, "%08X  %14.6g  %d  was %.6g %d\n", s_cand[k].ea, (double)as_f(v), (int32_t)v,
                    (double)as_f(s_cand[k].first), (int32_t)s_cand[k].first);
        }
    } else if (!strcmp(cmd, "peek")) {
        const uint32_t ea = (uint32_t)strtoul(a1, nullptr, 16);
        const int n = a2[0] ? atoi(a2) : 16;
        for (int k = 0; k < n; k++) {
            const uint32_t v = be32(vm_base + ea + 4u * (uint32_t)k);
            fprintf(out, "%08X  %08X  %14.6g  %d\n", ea + 4u * (uint32_t)k, v, (double)as_f(v), (int32_t)v);
        }
    } else if (!strcmp(cmd, "poke") || !strcmp(cmd, "pokei")) {
        const uint32_t ea = (uint32_t)strtoul(a1, nullptr, 16);
        wr32(vm_base + ea, cmd[4] == 'i' ? (uint32_t)atol(a2) : f_bits((float)atof(a2)));
        fprintf(out, "wrote %08X\n", ea);
    } else if (!strcmp(cmd, "freeze")) {
        if (s_freeze.size() < 32) s_freeze.push_back({ (uint32_t)strtoul(a1, nullptr, 16), f_bits((float)atof(a2)) });
        fprintf(out, "frozen: %zu\n", s_freeze.size());
    } else if (!strcmp(cmd, "unfreeze")) {
        s_freeze.clear();
        fprintf(out, "frozen: 0\n");
    } else if (!strcmp(cmd, "ptr")) {
        const uint32_t ea = (uint32_t)strtoul(a1, nullptr, 16);
        const uint32_t back = a2[0] ? (uint32_t)strtoul(a2, nullptr, 16) : 0x2000u;
        size_t found = 0;
        for_resident([&](uint32_t page) {
            const uint8_t* p = vm_base + page;
            for (size_t i = 0; i < kPage; i += 4) {
                const uint32_t v = be32(p + i);
                if (v <= ea && ea - v <= back && found < 400) { fprintf(out, "%08X -> %08X (+0x%X)\n", (uint32_t)(page + i), v, ea - v); found++; }
            }
        });
        fprintf(out, "pointers: %zu%s\n", found, found >= 400 ? " (cut at 400)" : "");
    } else if (!strcmp(cmd, "obj")) {
        /* Every object whose first word is <vtable>, with its first [words]
         * words (64): the live instances of one C++ class. */
        const uint32_t vt = (uint32_t)strtoul(a1, nullptr, 16);
        const int n = a2[0] ? atoi(a2) : 64;
        size_t found = 0;
        for_resident([&](uint32_t page) {
            const uint8_t* p = vm_base + page;
            for (size_t i = 0; i < kPage; i += 4) {
                if (be32(p + i) != vt || found >= 16) continue;
                const uint32_t ea = (uint32_t)(page + i);
                fprintf(out, "object %08X\n", ea); found++;
                for (int k = 0; k < n; k++) {
                    const uint32_t v = be32(vm_base + ea + 4u * (uint32_t)k);
                    fprintf(out, "  +%03X  %08X  %14.6g  %d\n", 4 * k, v, (double)as_f(v), (int32_t)v);
                }
            }
        });
        fprintf(out, "objects: %zu\n", found);
    } else if (!strcmp(cmd, "objp")) {
        /* objp <vtable> <off> [words]: the object each instance points to at
         * +off (a component the class keeps by pointer), dumped. */
        char a3[64] = "";
        sscanf(line, "%*s %*s %*s %63s", a3);
        const uint32_t vt = (uint32_t)strtoul(a1, nullptr, 16);
        const uint32_t off = (uint32_t)strtoul(a2, nullptr, 16);
        const int n = a3[0] ? atoi(a3) : 32;
        size_t found = 0;
        for_resident([&](uint32_t page) {
            const uint8_t* p = vm_base + page;
            for (size_t i = 0; i < kPage; i += 4) {
                if (be32(p + i) != vt || found >= 8) continue;
                const uint32_t obj = (uint32_t)(page + i), to = be32(vm_base + obj + off);
                found++;
                fprintf(out, "object %08X +0x%X -> %08X\n", obj, off, to);
                if (to < 0x10000 || to >= kLimit) continue;
                for (int k = 0; k < n; k++) {
                    const uint32_t v = be32(vm_base + to + 4u * (uint32_t)k);
                    fprintf(out, "  +%03X  %08X  %14.6g  %d\n", 4 * k, v, (double)as_f(v), (int32_t)v);
                }
            }
        });
        fprintf(out, "objects: %zu\n", found);
    } else if (!strcmp(cmd, "str")) {
        /* Every copy of an ASCII string (no spaces), e.g. a level path. */
        const size_t len = strlen(a1);
        size_t found = 0;
        if (len) for_resident([&](uint32_t page) {
            const uint8_t* p = vm_base + page;
            for (size_t i = 0; i < kPage && found < 64; i++)
                if (p[i] == (uint8_t)a1[0] && page + i + len <= kLimit && !memcmp(p + i, a1, len)) {
                    fprintf(out, "%08X\n", (uint32_t)(page + i)); found++;
                }
        });
        fprintf(out, "strings: %zu\n", found);
    } else {
        fprintf(out, "unknown command\n");
    }
}

void* body(void*)
{
    const std::string cmd_path = s_dir + "/cmd", out_path = s_dir + "/out.txt";
    for (;;) {
        usleep(10000);
        for (const Freeze& f : s_freeze) wr32(vm_base + f.ea, f.be);
        FILE* c = fopen(cmd_path.c_str(), "r");
        if (!c) continue;
        char line[256] = "";
        const bool got = fgets(line, sizeof line, c) != nullptr;
        fclose(c);
        if (!got || !strchr(line, '\n')) continue;      /* still being written */
        line[strcspn(line, "\n")] = 0;
        FILE* out = fopen(out_path.c_str(), "a");
        if (out) { run(line, out); fprintf(out, "done %s\n", line); fclose(out); }
        unlink(cmd_path.c_str());
    }
    return nullptr;
}
}  // namespace

void afro_memscan_start(void)
{
    const char* dir = getenv("AFRO_MEMSCAN");
    if (!dir || !*dir || !vm_base) return;
    s_dir = dir;
    pthread_t th;
    if (pthread_create(&th, nullptr, body, nullptr) == 0) {
        pthread_detach(th);
        fprintf(stderr, "[memscan] commands in %s/cmd, answers in %s/out.txt\n", dir, dir);
    }
}
