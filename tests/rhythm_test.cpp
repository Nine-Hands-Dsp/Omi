// Rythmiques rapides : meme note repetee (croches, doubles, gallop, tremolo), palm mute, notes qui sonnent, riffs, power chords.
// Cordes simulees par guide d'onde (mediator qui touche puis relache la corde, micro pres du chevalet, paume).
// Compte pour chaque coup de mediator : note captee (NoteOn dans la fenetre du coup), hauteur juste, et notes en trop.
// g++ -O2 -std=c++17 tests/rhythm_test.cpp && ./a.out [-v]
#ifndef OMI_HDR
#define OMI_HDR "../OmiDSP.h"
#endif
#include OMI_HDR
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <random>
static const double FS = 48000.0;
static double hz (int m) { return 440.0 * std::pow (2.0, (m - 69) / 12.0); }
struct Str
{
    std::vector<float> d; int w = 0; double len = 100; float lp = 0, g = 0.99f, bright = 0.5f; float dc = 0;
    void init() { d.assign (4096, 0.0f); w = 0; }
    void tune (int midi, bool mute)
    {
        const double f = hz (midi); bright = mute ? 0.45f : 0.75f;
        const double phase = (1.0 - bright) / bright;                                  // retard du passe-bas de boucle
        len = FS / f - phase; const double t60 = mute ? 0.35 : 3.5; g = (float) std::pow (10.0, -3.0 / (f * t60));
    }
    float rd (double back) const { const double p = w - back + 8192.0; const int i = (int) p; const float fr = (float) (p - i); return d[i & 4095] * (1 - fr) + d[(i + 1) & 4095] * fr; }
    float tick (float in, float touch)          // touch 0..1 : mediator / main qui etouffe
    {
        float y = rd (len); lp += bright * (y - lp); y = lp * g * (1.0f - touch);
        d[w & 4095] = y + in; w = (w + 1) & 4095;
        return d[(w - 1) & 4095] - rd (len * 0.09);                                    // micro a 9 % de la corde
    }
};
struct Hit { double t; std::vector<std::pair<int,int>> n; bool mute; float vel; };      // n = (corde, note)
struct Res { int hits = 0, any = 0, good = 0, extra = 0; double lat = 0; };
static bool verbose = false;
Res run (const char* title, const std::vector<Hit>& hits, float lowest, int feel, unsigned seed, float sens = -48.0f)
{
    std::mt19937 rng (seed); std::normal_distribution<float> nd (0, 1); std::uniform_real_distribution<float> ud (0, 1);
    Str st[7]; for (auto& s : st) s.init();
    const int N = (int) ((hits.back().t + 0.35) * FS); std::vector<float> x (N, 0.0f);
    std::vector<float> exc[7], tch[7]; for (int k = 0; k < 7; ++k) { exc[k].assign (N + 9999, 0.0f); tch[k].assign (N + 9999, 0.0f); }
    std::vector<std::vector<std::pair<int,std::pair<int,bool>>>> tune (7);
    std::vector<float> pick (N + 9999, 0.0f);
    for (size_t h = 0; h < hits.size(); ++h)
    {
        const auto& H = hits[h]; int k0 = 0;
        for (auto& p : H.n)
        {
            const int a = (int) (H.t * FS) + (k0++) * (int) (0.0015 * FS);              // cordes grattees l'une apres l'autre
            const int c = (int) ((0.006 + 0.008 * ud (rng)) * FS);                       // le mediator touche la corde 6-14 ms avant
            for (int i = std::max (0, a - c); i < a; ++i) tch[p.first][i] = 0.25f;
            const double per = FS / hz (p.second); const float v = H.vel * (0.85f + 0.3f * ud (rng));
            const int L = std::max (24, (int) (per * 0.16)), R = (int) (0.0004 * FS);       // corde pincee a 16 % : echelon de vitesse (spectre en 1/n)
            for (int i = 0; i < L + R; ++i)
            {
                const float w = std::min (1.0f, std::min ((float) i / R, (float) (L + R - i) / R));
                exc[p.first][a + i] += v * w * 0.06f;
            }
            for (int i = 0; i < (int) per; ++i) exc[p.first][a + i] -= v * 0.06f * (float) L / (float) per;   // moyenne nulle
            tune[p.first].push_back ({ a, { p.second, H.mute } });
        }
        if (true) for (int k = 0; k < 7; ++k)                                              // les autres cordes sont etouffees par les mains
        {
            bool used = false; for (auto& p : H.n) used |= p.first == k;
            if (! used) for (int i = 0; i < (int) (0.05 * FS); ++i) tch[k][(int) (H.t * FS) + i] = std::max (tch[k][(int) (H.t * FS) + i], 0.60f);
        }
        const int a = (int) (H.t * FS); for (int i = 0; i < (int) (0.003 * FS); ++i) pick[a + i] += 0.02f * H.vel * nd (rng) * std::exp (-i / (0.001f * (float) FS));
    }
    size_t ti[7] {}; 
    for (int i = 0; i < N; ++i)
    {
        float s = 0;
        for (int k = 0; k < 7; ++k)
        {
            while (ti[k] < tune[k].size() && tune[k][ti[k]].first <= i) { st[k].tune (tune[k][ti[k]].second.first, tune[k][ti[k]].second.second); ++ti[k]; }
            if (ti[k] > 0) s += st[k].tick (exc[k][i], tch[k][i]);
        }
        x[i] = s + pick[i] + 0.0004f * nd (rng);
    }
    float pk = 0; for (float v : x) pk = std::max (pk, std::abs (v)); for (float& v : x) v *= 0.35f / pk;     // ~ -9 dBFS crete
    if (const char* d = std::getenv ("DUMP")) { if (std::strstr (title, d)) { FILE* f = std::fopen ("/tmp/exp/dump.f32", "wb"); std::fwrite (x.data(), 4, x.size(), f); std::fclose (f); } }
    if (std::getenv ("ALLDUMP") && feel == 1) { static double off = 0; FILE* f = std::fopen ("/tmp/exp/w_sim.f32", "ab"); std::fwrite (x.data(), 4, x.size(), f); std::fclose (f);
        f = std::fopen ("/tmp/exp/on_sim.f32", "ab"); for (auto& h : hits) { float t = (float) (off + h.t); std::fwrite (&t, 4, 1, f); } std::fclose (f); off += N / FS; }
    omi::Tracker tr; tr.prepare (FS); omi::Settings s; s.minOut = -1; s.sensDb = sens; s.lowestHz = lowest; s.feel = feel;
    omi::Event ev[omi::Tracker::maxEvents]; int nEv = 0; Res r; r.hits = (int) hits.size();
    std::vector<int> got (hits.size(), -1); std::string ex;
    for (int p = 0; p < N; p += 128)
    {
        const int n = std::min (128, N - p); tr.process (x.data() + p, n, s, ev, nEv);
        for (int e = 0; e < nEv; ++e) if (ev[e].type == omi::Event::NoteOn)
        {
            const double t = (p + ev[e].sample) / FS; size_t k = 0; while (k + 1 < hits.size() && hits[k + 1].t + 0.006 <= t) ++k;
            if (got[k] < 0) { got[k] = ev[e].b / 128; ++r.any; if (got[k] == hits[k].n[0].second) { ++r.good; r.lat += (t - hits[k].t) * 1000; } }
            else { ++r.extra; if (verbose) ex += " " + std::to_string (k) + ":" + std::to_string (ev[e].b / 128 - hits[k].n[0].second) + "@" + std::to_string ((int) ((t - hits[k].t) * 1000)); }
        }
    }
    if (verbose) { std::printf ("%-44s", title); for (size_t k = 0; k < hits.size(); ++k) std::printf ("%s", got[k] < 0 ? "." : got[k] == hits[k].n[0].second ? "O" : ("[" + std::to_string (got[k] - hits[k].n[0].second) + "]").c_str()); std::printf (" +%d %s\n", r.extra, ex.c_str()); }
    return r;
}
std::vector<Hit> chug (std::vector<int> notes, double step, int n, bool mute, std::vector<double> pat, int voices, bool gapless = true)
{
    std::vector<Hit> h; double t = 0.1; const int openS[7] = { 31, 38, 43, 48, 53, 57, 62 }; (void) gapless; (void) openS;
    for (int i = 0; i < n; ++i)
    {
        const int m = notes[i % notes.size()]; const int str = m < 38 ? 0 : m < 43 ? 1 : m < 48 ? 2 : 3;
        Hit k; k.t = t; k.mute = mute; k.vel = (i % 2 ? 0.75f : 1.0f);                  // aller-retour : retour plus faible
        k.n.push_back ({ str, m }); if (voices > 1) k.n.push_back ({ str + 1, m + 7 }); if (voices > 2) k.n.push_back ({ str + 2, m + 12 });
        h.push_back (k); t += step * pat[i % pat.size()];
    }
    return h;
}
int main (int argc, char** argv)
{
    verbose = argc > 1 && ! std::strcmp (argv[1], "-v");
    struct Case { const char* grp; std::string name; std::vector<Hit> h; };
    std::vector<Case> cs; auto add = [&] (const char* g, std::string n, std::vector<Hit> h) { cs.push_back ({ g, n, h }); };
    for (int bpm : { 120, 160, 200 })
    {
        const double d = 15.0 / bpm; const std::string b = std::to_string (bpm);
        for (bool m : { true, false })
        {
            const std::string pm = m ? " PM" : " ouvert";
            add ("repet", "G1 doubles " + b + pm, chug ({ 31 }, d, 24, m, { 1 }, 1));
            add ("repet", "D2 doubles " + b + pm, chug ({ 38 }, d, 24, m, { 1 }, 1));
            add ("repet", "G2 doubles " + b + pm, chug ({ 43 }, d, 24, m, { 1 }, 1));
            add ("gallop", "G1 gallop " + b + pm, chug ({ 31 }, d, 24, m, { 2, 1, 1 }, 1));
            add ("gallop", "A1 gallop inv " + b + pm, chug ({ 33 }, d, 24, m, { 1, 1, 2 }, 1));
            add ("riff", "riff G1 " + b + pm, chug ({ 31, 31, 34, 31, 31, 36, 31, 33, 31, 31, 38, 37 }, d, 24, m, { 1 }, 1));
            add ("riff", "riff cordes " + b + pm, chug ({ 31, 38, 31, 41, 31, 43, 38, 31 }, d, 24, m, { 1 }, 1));
            add ("power", "power G1 " + b + pm, chug ({ 31 }, d, 16, m, { 2, 1, 1 }, 2));
            add ("power", "power riff " + b + pm, chug ({ 31, 31, 34, 36 }, d, 16, m, { 2 }, 2));
            {   // palm mute sur la corde grave puis power chord qui sonne, le plus courant en metal
                auto h = chug ({ 31, 31, 31, 31, 31, 34 }, d, 24, true, { 1 }, 1);
                for (size_t i = 0; i < h.size(); ++i) if (i % 6 == 3 || i % 6 == 5) { h[i].mute = m; h[i].n.push_back ({ 1, h[i].n[0].second + 7 }); }
                add ("mixte", "mute + power " + b + pm, h);
            }
            add ("power", "power D2 " + b + pm, chug ({ 38, 38, 41, 43 }, d, 16, m, { 2 }, 2));
        }
    }
    for (int feel : { 0, 1 })
        for (const char* g : { "repet", "gallop", "riff", "power", "mixte" })
        {
            Res a; for (auto& c : cs) if (! std::strcmp (c.grp, g)) for (unsigned sd : { 1u, 2u, 3u })
            { if (verbose && sd > 1) continue; auto r = run (c.name.c_str(), c.h, 41.2f, feel, sd); a.hits += r.hits; a.any += r.any; a.good += r.good; a.extra += r.extra; a.lat += r.lat; }
            std::printf ("%s %-7s coups %4d | captes %5.1f%% | justes %5.1f%% | en trop %4.1f%% | latence %.1f ms\n", feel ? "Normal" : "Fast  ", g, a.hits, 100.0 * a.any / a.hits, 100.0 * a.good / a.hits, 100.0 * a.extra / a.hits, a.good ? a.lat / a.good : 0.0);
        }
}
