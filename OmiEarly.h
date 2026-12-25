#pragma once
#include <algorithm>
#include <cmath>

//==============================================================================
// OMI (NINE HANDS | DSP) - hauteurs candidates juste apres une attaque.
// Toutes les 2 ms, le signal recu depuis le coup de mediator est analyse seul : chaque maximum de ressemblance entre la corde et
// elle-meme decalee d'une periode devient un candidat, decrit par 19 indices (nettete, sous-multiples, note jouee juste avant,
// energie, accord...). OmiModel.h donne ensuite la confiance de chacun.
//==============================================================================
namespace omi
{
struct EarlyCand { float tau = 0, r = 0; float f[19] {}; };             // periode (echantillons), ressemblance, indices

struct Early
{
    static constexpr int maxLag = 400, maxSamples = 1200, maxCand = 10;
    enum Index { iClarity, iOverlap, iPitch, iHalf, iThird, iTwoThirds, iOneAndHalf, iDouble, iShorter, iLonger, iSameNote, iRecentNote,
                 iPeriods, iWindowEnergy, iLevelStep, iChord, iToBest, iTime, iSteady };

    // at (i) : signal decime, i = 0 pour le plus recent ; count = echantillons recus depuis l'attaque ; notePeriod = periode de la note
    // en cours (0 = aucune) ; recent = hauteurs des 8 dernieres notes ; energyBefore = energie avant l'attaque.
    // Rend le nombre de candidats, le plus net en premier.
    template <class At> int run (const At& at, int count, double fsd, float lowestHz, float notePeriod, const float* recent, float energyBefore, EarlyCand* out)
    {
        const float tLow = (float) (fsd / (std::max (20.0f, lowestHz) * 0.965f));
        const int tMin = std::max (4, (int) std::floor (fsd / 1500.0)), tMax = std::min (maxLag - 2, (int) std::ceil (fsd / (std::max (20.0f, lowestHz) * 0.965f)));
        const int wMin = (int) (0.012 * fsd), wShort = (int) (0.0030 * fsd), wChord = (int) (0.006 * fsd);
        const int n = std::min (count, 1100); for (int i = 0; i < n; ++i) x[i] = at (i);

        // ressemblance (-1 a 1) pour chaque decalage, fenetre de 0,8 periode (au moins 12 ms) ou plus courte si le signal manque encore
        int top = 0;
        for (int t = 1; t <= tMax + 1; ++t)
        {
            const int w = std::min (std::max (wMin, (int) (0.8f * t)), n - t);
            if (w < std::max (wShort, (int) (0.22f * t))) break;
            double a = 0, m = 0;
            for (int i = 0; i < w; ++i) { a += x[i] * x[i + t]; m += x[i] * x[i] + x[i + t] * x[i + t]; }
            r[t] = m > 1e-14 ? (float) (2 * a / m) : 0.0f; top = t;
        }
        if (top < tMin + 2) return 0;

        // maxima apres le premier passage par zero, les plus nets d'abord
        const int lim = std::min (top - 1, tMax);
        int z = 1; while (z <= lim && r[z] > 0.0f) ++z;
        struct Peak { float tau, r; } c[64]; int k = 0;
        for (int t = std::max (z, tMin); t <= lim && k < 64; ++t)
            if (r[t] > 0.45f && r[t] >= r[t - 1] && r[t] > r[t + 1])
            {
                const float a = r[t - 1], b = r[t], d = r[t + 1], den = a - 2 * b + d;
                c[k++] = { (float) t + (std::abs (den) > 1e-9f ? std::clamp (0.5f * (a - d) / den, -1.0f, 1.0f) : 0.0f), b };
            }
        std::sort (c, c + k, [] (const Peak& p, const Peak& q) { return p.r > q.r; });
        k = std::min (k, maxCand - 2);

        // power chord : sa fondamentale n'est pas toujours un maximum ; les deux meilleurs creux du residu a deux peignes sont ajoutes
        {
            float T = tLow, best[2] = { 1, 1 }, bestT[2] = { 0, 0 }, p1 = 1, p2 = 1, T1 = 0;
            for (int i = 0; i < 90 && T > 1.2f * tMin; ++i, T *= 0.98f)
            {
                const int w = std::max (wChord, (int) (chordWindow * T));
                const float v = w + (int) (T * 5.0f / 3.0f) + 3 <= n ? chordResidue (T, w) : 1.0f;
                if (p1 < p2 && p1 <= v && p1 < 0.30f)
                {
                    if (p1 < best[0]) { best[1] = best[0]; bestT[1] = bestT[0]; best[0] = p1; bestT[0] = T1; }
                    else if (p1 < best[1]) { best[1] = p1; bestT[1] = T1; }
                }
                p2 = p1; p1 = v; T1 = T;
            }
            for (int j = 0; j < 2; ++j)
                if (bestT[j] > 0 && bestT[j] < top)
                {
                    bool known = false; for (int i = 0; i < k; ++i) known |= std::abs (c[i].tau / bestT[j] - 1.0f) < 0.03f;
                    if (! known) { c[k++] = { bestT[j], r[(int) (bestT[j] + 0.5f)] }; }
                }
        }

        auto around = [&] (float t, float tol)                                // ressemblance autour d'un decalage ; -1 = pas encore visible
        {
            const int a = std::max (1, (int) std::floor (t * (1 - tol))), b = (int) std::ceil (t * (1 + tol));
            if (b > top) return -1.0f;
            float v = -1.0f; for (int i = a; i <= b; ++i) v = std::max (v, r[i]);
            return v;
        };
        auto pitch  = [fsd] (float t) { return 69.0f + 12.0f * std::log2 ((float) fsd / t / 440.0f); };
        auto close  = [] (float a, float b) { return std::exp (-0.5f * (a - b) * (a - b) / 0.36f); };
        double all = 0; for (int i = 0; i < n; ++i) all += x[i] * x[i];
        all /= std::max (1, n);

        for (int i = 0; i < k; ++i)
        {
            auto& q = out[i]; q.tau = c[i].tau; q.r = c[i].r;
            const float T = q.tau, midi = pitch (T); const int w = std::min (std::max (wMin, (int) (0.8f * T)), n - (int) T);
            float shorter = 0, longer = -1;
            for (int t = std::max (z, tMin); t <= top; ++t) { if (t < 0.93f * T) shorter = std::max (shorter, r[t]); else if (t > 1.07f * T) longer = std::max (longer, r[t]); }
            double e = 0; for (int j = 0; j < w; ++j) e += x[j] * x[j];
            e /= std::max (1, w);
            const int wc = std::max (wChord, (int) (chordWindow * T));
            float played = 0; for (int j = 0; j < 8; ++j) if (recent[j] > 0) played = std::max (played, close (midi, recent[j]) * (1.0f - 0.08f * j));
            float* f = q.f;
            f[iClarity]      = -std::log10 (1.02f - std::min (1.0f, q.r));
            f[iOverlap]      = std::min (1.2f, (float) w / T);
            f[iPitch]        = (midi - 45.0f) / 12.0f;
            f[iHalf]         = T * 0.5f >= tMin ? around (T * 0.5f, 0.03f) : 0.0f;
            f[iThird]        = T / 3.0f >= tMin ? around (T / 3.0f, 0.03f) : 0.0f;
            f[iTwoThirds]    = around (T * 2.0f / 3.0f, 0.03f);
            f[iOneAndHalf]   = around (T * 1.5f, 0.02f);
            f[iDouble]       = around (T * 2.0f, 0.02f);
            f[iShorter]      = shorter;
            f[iLonger]       = longer;
            f[iSameNote]     = notePeriod > 0 ? close (midi, pitch (notePeriod)) : 0.0f;
            f[iRecentNote]   = played;
            f[iPeriods]      = std::min (4.0f, (float) count / T);
            f[iWindowEnergy] = std::clamp ((float) std::log10 ((e + 1e-12) / (all + 1e-12)), -1.5f, 1.5f);
            f[iLevelStep]    = std::clamp ((float) std::log10 ((all + 1e-12) / (energyBefore + 1e-12)), -2.0f, 2.0f);
            f[iChord]        = wc + (int) (T * 5.0f / 3.0f) + 3 <= n ? chordResidue (T, wc) : -1.0f;
            f[iToBest]       = q.r - c[0].r;
            f[iTime]         = std::min (0.08f, (float) (count / fsd)) * 20.0f;
            f[iSteady]       = 0.0f;                                        // constance d'une analyse a l'autre : remplie par le suivi
        }
        return k;
    }

private:
    static constexpr float chordWindow = 0.30f;
    float r[maxLag + 4] {}, x[maxSamples] {};

    float read (float p) const { const int a = (int) p; const float f = p - (float) a; return x[a] + f * (x[a + 1] - x[a]); }
    // energie restante apres deux peignes (fondamentale de periode T et quinte), rapportee a l'attendu sans ressemblance
    float chordResidue (float T, int w) const
    {
        const float q = T * 2.0f / 3.0f; double e = 0, m = 0;
        for (int j = 0; j < w; ++j)
        {
            const float a = x[j], b = read (j + T), c = read (j + q), d = read (j + T + q), y = a - b - c + d;
            e += y * y; m += a * a + b * b + c * c + d * d;
        }
        return m > 1e-14 ? (float) (e / m) : 1.0f;
    }
};
} // namespace omi
