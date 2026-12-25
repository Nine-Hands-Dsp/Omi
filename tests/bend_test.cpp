// Bends, vibratos et coups de mediator sur cordes graves et detendues : la hauteur envoyee (note + pitch bend) est comparee a la note
// jouee + le bend voulu. Les cordes simulees partent trop haut a l'attaque (jusqu'a un demi-ton), comme de vraies cordes detendues :
// cette montee ne doit s'entendre ni dans la note ni dans le pitch bend. Une seule note par coup de mediator est attendue.
// g++ -O2 -std=c++17 tests/bend_test.cpp && ./a.out [-v]
#include "../OmiDSP.h"
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <vector>
static const double FS = 48000.0, PI = 3.14159265358979323846;
static double hz (double m) { return 440.0 * std::pow (2.0, (m - 69.0) / 12.0); }
static double ramp (double t, double a, double b) { const double x = std::clamp ((t - a) / (b - a), 0.0, 1.0); return x * x * (3 - 2 * x); }
struct Pick { double t; float vel; };
struct Scene { std::string name; double midi, dur; std::vector<Pick> picks; std::function<double (double)> bend; };
struct Audio { std::vector<float> x; std::vector<double> wanted, level; };

Audio synth (const Scene& sc, unsigned seed)
{
    std::mt19937 rng (seed); std::normal_distribution<float> nd (0, 1); std::uniform_real_distribution<float> ud (0, 1);
    const int N = (int) (sc.dur * FS), H = 60; Audio A; A.x.assign (N, 0.0f); A.wanted.assign (N, 0.0); A.level.assign (N, 0.0);
    const double pick = 0.10 + 0.12 * ud (rng), coil = 0.05 + 0.15 * ud (rng), B = (sc.midi < 45 ? 1.2e-4 : 0.6e-4) * (0.6 + 0.8 * ud (rng));
    const double glide = (sc.midi < 36 ? 0.75 : sc.midi < 45 ? 0.45 : 0.15) * (0.6 + 0.6 * ud (rng)), weak = sc.midi < 40 ? 0.25 + 0.5 * ud (rng) : 1.0;
    std::vector<double> amp (H + 1, 0.0); double t0 = -1, phi = 0; float vel = 0; size_t k = 0;
    for (int i = 0; i < N; ++i)
    {
        const double t = i / FS;
        while (k < sc.picks.size() && sc.picks[k].t <= t)
        {
            t0 = sc.picks[k].t; vel = sc.picks[k].vel * (0.9f + 0.2f * ud (rng)); ++k; phi = 0;
            for (int h = 1; h <= H; ++h) amp[h] = std::sin (PI * h * pick) / h * std::sin (PI * h * coil) * (h == 1 ? weak : 1.0);
        }
        const double b = sc.bend (t), f = hz (sc.midi + b + (t0 >= 0 ? glide * vel * vel * std::exp (-(t - t0) / 0.10) : 0.0));
        A.wanted[i] = sc.midi + b; phi += f / FS;
        double s = 0, touch = 1; if (k < sc.picks.size()) touch = 1.0 - 0.75 * ramp (t, sc.picks[k].t - 0.010, sc.picks[k].t - 0.002);       // le mediator touche la corde
        if (t0 >= 0)
            for (int h = 1; h <= H; ++h)
            {
                const double fh = h * std::sqrt (1 + B * h * h); if (fh * f > 8000) break;
                s += amp[h] * std::exp (-(t - t0) * (0.7 + 0.10 * h + 0.002 * h * h)) * std::sin (2 * PI * fh * phi);
            }
        A.x[i] = (float) (s * vel * touch + (t0 >= 0 && t - t0 < 0.005 ? nd (rng) * std::exp (-(t - t0) / 0.0012) * 0.025 * vel : 0.0) + 0.00025 * nd (rng));
    }
    float top = 0; for (float v : A.x) top = std::max (top, std::abs (v));
    double e = 0; for (int i = 0; i < N; ++i) { A.x[i] *= 0.35f / top; e = std::max (std::abs ((double) A.x[i]), e * 0.99965); A.level[i] = 20 * std::log10 (e + 1e-9); }
    return A;
}

int main (int argc, char**)
{
    std::vector<Scene> sc;
    auto bend = [] (double a, double d, double n, double b, double r) { return [=] (double t) { return n * (ramp (t, a, a + d) - ramp (t, b, b + r)); }; };
    for (double m : { 32.0, 34.0, 37.0, 39.0, 44.0, 49.0, 54.0 })
    {
        const std::string n = std::to_string ((int) m);
        for (double d : { 0.10, 0.25 }) for (double k : { 1.0, 2.0, 3.0 }) sc.push_back ({ n + " bend +" + std::to_string ((int) k) + " en " + std::to_string ((int) (d * 1000)) + " ms", m, 1.5, { { 0.10, 1.0f } }, bend (0.35, d, k, 0.95, 0.18) });
        sc.push_back ({ n + " bend +2 des l'attaque", m, 1.2, { { 0.10, 1.0f } }, bend (0.12, 0.14, 2.0, 0.8, 0.15) });
        sc.push_back ({ n + " vibrato", m, 1.6, { { 0.10, 1.0f } }, [] (double t) { return t < 0.35 ? 0.0 : 0.5 * (1 - std::cos (2 * PI * 4.5 * (t - 0.35))); } });
        sc.push_back ({ n + " bend +2, corde rejouee", m, 1.6, { { 0.10, 1.0f }, { 0.65, 0.9f }, { 0.90, 0.9f }, { 1.20, 1.0f } }, bend (0.35, 0.15, 2.0, 1.02, 0.12) });
        sc.push_back ({ n + " sans bend", m, 1.6, { { 0.10, 1.0f }, { 0.50, 1.0f }, { 0.90, 1.0f }, { 1.20, 1.0f } }, [] (double) { return 0.0; } });
    }
    int bad = 0;
    for (int range : { 4, 12 })
    {
        int picks = 0, notes = 0, wrong = 0; double lag = 0; std::vector<double> err;
        omi::Tracker tr; tr.prepare (FS);                                        // le meme suivi pour toutes les scenes : la montee d'attaque s'apprend en jouant
        for (auto& c : sc) for (unsigned seed : { 1u, 2u })
        {
            const auto A = synth (c, seed * 7919u + (unsigned) (c.midi * 13)); const int N = (int) A.x.size();
            omi::Settings s; s.minOut = -1; s.sensDb = -44.0f; s.lowestHz = 51.91f; s.feel = 0; s.bendRange = range;
            omi::Event ev[omi::Tracker::maxEvents]; int k = 0, note = -1, pos = 0, ons = 0; double b = 0; std::vector<double> sent (N, -1.0);
            auto fill = [&] (int to) { for (; pos < to; ++pos) sent[pos] = note < 0 ? -1.0 : note + b; };
            for (int p = 0; p < N; p += 64)
            {
                const int n = std::min (64, N - p); tr.process (A.x.data() + p, n, s, ev, k);
                for (int e = 0; e < k; ++e)
                {
                    fill (p + ev[e].sample);
                    if (ev[e].type == omi::Event::NoteOn) { note = ev[e].b / 128; ++ons; } else if (ev[e].type == omi::Event::NoteOff) note = -1;
                    else if (ev[e].type == omi::Event::Bend) b = (ev[e].b - 8192) / 8191.0 * range;
                }
            }
            fill (N);
            std::vector<float> quiet ((size_t) (0.3 * FS), 0.0f); for (size_t p = 0; p + 64 <= quiet.size(); p += 64) tr.process (quiet.data() + p, 64, s, ev, k);
            // retard : decalage qui aligne le mieux la hauteur envoyee sur la hauteur voulue ; ecarts mesures apres ce decalage
            auto eval = [&] (int L, std::vector<double>* out)
            {
                double e = 0, n = 0;
                for (int i = (int) (0.18 * FS); i < N; i += 48)
                {
                    if (A.level[i] < -40.0 || sent[i] < 0) continue;
                    bool attack = false; for (auto& p : c.picks) attack |= i / FS > p.t - 0.012 && i / FS < p.t + 0.060;
                    if (attack) continue;
                    const double d = std::clamp ((sent[i] - A.wanted[i - L]) * 100.0, -300.0, 300.0); e += d * d; ++n; if (out) out->push_back (std::abs (d));
                }
                return n > 0 ? e / n : 1e18;
            };
            double bestE = 1e18; int bestL = 0; for (int L = 0; L <= (int) (0.05 * FS); L += 48) { const double e = eval (L, nullptr); if (e < bestE - 1e-9) { bestE = e; bestL = L; } }
            eval (bestL, &err); picks += (int) c.picks.size(); notes += ons; wrong += ons != (int) c.picks.size(); lag += bestL / FS * 1000;
            if (argc > 1) std::printf ("+/-%-2d %-32s %d note(s) pour %zu coup(s), retard %2.0f ms, ecart %5.1f cents%s\n", range, c.name.c_str(), ons, c.picks.size(), bestL / FS * 1000, std::sqrt (bestE), ons != (int) c.picks.size() ? "   <--" : "");
        }
        std::sort (err.begin(), err.end()); const double med = err[err.size() / 2], p95 = err[err.size() * 95 / 100]; lag /= (double) sc.size() * 2;
        std::printf ("BEND +/-%-2d : %d coups, %d notes (%d scenes differentes), retard moyen %.1f ms, ecart median %.1f cents, 95 %% sous %.0f cents\n", range, picks, notes, wrong, lag, med, p95);
        bad += wrong > 0 || med > 10.0 || p95 > 35.0 || lag > 14.0;
    }
    std::printf ("%s\n", bad == 0 ? "ok" : "ECHEC");
    return bad;
}
