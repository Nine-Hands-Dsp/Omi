#pragma once
#include <atomic>
#include <memory>
#include <vector>
#include "OmiDSP.h"

//==============================================================================
// OMI (NINE HANDS | DSP) - conversion d'une prise audio enregistree en notes MIDI.
// Meme suivi qu'en jeu (OmiDSP.h), mais la prise entiere est connue :
//  1. un premier passage apprend les cordes (montee d'attaque, accord), un second releve les attaques et la hauteur toutes les 4 ms ;
//  2. chaque note recoit la hauteur qu'elle a vraiment tenue ; une premiere estimation fausse ne laisse pas de note parasite ;
//  3. les notes commencent au coup de mediator, sans le delai de reconnaissance, et finissent quand la corde est etouffee ;
//  4. en mode BEND, le pitch bend est reduit a quelques points relies par des droites, faciles a retoucher.
// Calcul pur (aucun appel a l'hote) : lance hors du thread audio.
//==============================================================================
namespace omi
{
struct Transcription
{
    struct Note { double start, end; int pitch, velocity; };       // secondes depuis le debut de la prise ; hauteur MIDI (transposition comprise)
    struct Bend { double time; float semis; bool ramp; };          // ramp : droite jusqu'au point suivant, sinon palier
    std::vector<Note> notes;
    std::vector<Bend> bends;
};

class Transcriber
{
public:
    std::atomic<float> progress { 0.0f };
    std::atomic<bool> cancel { false };

    // audio de la prise (mono), lu dans l'ordre : au debut les premieres minutes (learnSeconds), puis toute la prise
    struct Source
    {
        virtual ~Source() = default;
        virtual int read (long long position, float* out, int n) = 0;        // nombre d'echantillons lus ; attend s'ils ne sont pas encore la ; 0 = fin
    };
    static constexpr double learnSeconds = 180.0;                            // trois minutes suffisent pour connaitre les cordes

    Transcription run (Source& source, long long n, double sampleRate, Settings s)
    {
        Transcription out; progress = 0.0f;
        if (n < (long long) (0.05 * sampleRate)) return out;
        fs = sampleRate; s.active = true; set = s; cell = std::max (1, (int) (step * fs)); hp.highpass (fs, 30.0, 0.707); lp.lowpass (fs, 1500.0, 0.707); hp.reset(); lp.reset();
        ms = std::max (1, (int) (0.001 * fs));
        level.assign ((size_t) (n / cell) + 1, 0.0f); crest.assign ((size_t) (n / ms) + 1, 0.0f);
        auto tracker = std::make_unique<Tracker>();
        Trace trace;
        const long long learnLen = std::min (n, (long long) (learnSeconds * fs));
        const double total = (double) (learnLen + n);
        tracker->prepare (fs); if (! feed (*tracker, source, learnLen, 0.0, total, false)) return out;
        tracker->trace = &trace;
        tracker->prepare (fs); if (! feed (*tracker, source, n, (double) learnLen, total, true)) return out;    // ce qui a ete appris est garde
        smooth();
        segments (trace, n);
        missed();
        pitches (trace);
        ends();
        write (trace, out);
        progress = 1.0f;
        return out;
    }

    Transcription run (const float* x, long long n, double sampleRate, Settings s)
    {
        struct Memory : Source
        {
            Memory (const float* d, long long m) : data (d), size (m) {}
            int read (long long p, float* to, int k) override { k = (int) std::clamp (size - p, 0LL, (long long) k); std::copy (data + p, data + p + k, to); return k; }
            const float* data; long long size;
        } memory (x, n);
        return run (memory, n, sampleRate, s);
    }

private:
    struct Seg { double begin, end; int note; float pitch; bool picked; int support; int velocity; };
    std::vector<Seg> seg;
    std::vector<float> level;              // energie (dB) toutes les 4 ms, moyennee sur 20 ms
    std::vector<float> crest;              // crete du signal toutes les millisecondes
    double fs = 48000.0; int cell = 192, ms = 48; Settings set; Biquad hp, lp;
    static constexpr double step = 0.004;           // pas des mesures
    static constexpr double shortNote = 0.045;      // plus court : pas une note jouee
    static constexpr float rise = 9.0f;             // remontee du niveau (dB en 32 ms) qui signale un coup

    bool feed (Tracker& t, Source& source, long long n, double done, double total, bool measure)
    {
        Event ev[Tracker::maxEvents]; int k = 0; float x[4096]; const int block = 256;
        for (long long p = 0; p < n && ! cancel;)
        {
            const int got = source.read (p, x, (int) std::min ((long long) std::size (x), n - p)); if (got <= 0) break;
            for (int i = 0; i < got; i += block) t.process (x + i, std::min (block, got - i), set, ev, k);
            if (measure)
                for (int i = 0; i < got; ++i)
                {
                    const float y = lp.process (hp.process (x[i])); level[(size_t) ((p + i) / cell)] += y * y;
                    auto& c = crest[(size_t) ((p + i) / ms)]; c = std::max (c, std::abs (x[i]));
                }
            p += got; progress = (float) (0.98 * (done + (double) p) / total);
        }
        return ! cancel;
    }

    void smooth()
    {
        const std::vector<float> e (level); const int m = (int) e.size();
        for (int j = 0; j < m; ++j)
        {
            double v = 0; int c = 0; for (int d = -2; d <= 2; ++d) if (j + d >= 0 && j + d < m) { v += (double) e[(size_t) (j + d)] / cell; ++c; }
            level[(size_t) j] = (float) (10.0 * std::log10 (v / c + 1e-12));
        }
    }

    void segments (const Trace& tr, long long n)
    {
        seg.clear(); size_t stop = 0;
        for (size_t i = 0; i < tr.starts.size(); ++i)
        {
            const auto& a = tr.starts[i]; Seg q {};
            q.note = a.note; q.pitch = a.pitch; q.picked = a.picked; q.begin = (double) a.attack / fs;
            if (! a.picked)
            {
                // changement sans coup : la hauteur a change quand la moitie de la fenetre d'analyse l'a vue
                size_t f = firstFrameAfter (tr, a.at); double b = (double) a.at / fs;
                while (f > 0 && std::abs (tr.frames[f - 1].midi - (float) a.note) < 0.7f) { --f; b = ((double) tr.frames[f].at - 0.5 * tr.frames[f].span) / fs; }
                q.begin = b;
            }
            const long long next = i + 1 < tr.starts.size() ? tr.starts[i + 1].at : n;
            while (stop < tr.stops.size() && tr.stops[stop] <= a.at) ++stop;
            q.end = (double) (stop < tr.stops.size() ? std::min (next, tr.stops[stop]) : next) / fs;
            if (! seg.empty()) { q.begin = std::max (q.begin, seg.back().begin + 0.004); seg.back().end = std::min (seg.back().end, q.begin); }
            seg.push_back (q);
        }
    }
    static size_t firstFrameAfter (const Trace& tr, long long at)
    {
        return (size_t) (std::upper_bound (tr.frames.begin(), tr.frames.end(), at, [] (long long v, const Trace::Frame& f) { return v < f.at; }) - tr.frames.begin());
    }

    // coups passes inapercus en jeu (note etouffee rejouee tout de suite, coup faible) : le niveau remonte nettement au milieu d'une note
    void missed()
    {
        const double dt = (double) cell / fs; std::vector<Seg> all;
        for (size_t i = 0; i < seg.size(); ++i)
        {
            auto q = seg[i]; const auto a = (long long) (q.begin / dt), b = std::min ((long long) level.size() - 4, (long long) (q.end / dt));
            for (long long t = a + 15; t < b - 9; ++t)
            {
                float low = 0.0f; long long at = t; for (long long k = 1; k <= 8; ++k) if (level[(size_t) (t - k)] < low) { low = level[(size_t) (t - k)]; at = t - k; }
                if (level[(size_t) t] < low + rise || level[(size_t) t] < set.sensDb - 8.0f) continue;
                while (at < t && level[(size_t) at] < low + 3.0f) ++at;
                const double begin = ((double) at + 1.5) * dt; if (begin - q.begin < 0.050) continue;
                auto next = q; next.begin = begin; next.picked = true; q.end = begin; all.push_back (q); q = next; t = std::max (t, at + 12);
            }
            all.push_back (q);
        }
        seg.swap (all);
    }

    // chaque note recoit la hauteur qu'elle a tenue ; les fausses pistes du debut et les notes de passage disparaissent
    void pitches (const Trace& tr)
    {
        for (auto& q : seg)
        {
            float score[128] {}; int count[128] {};
            // en mode BEND la note est celle du debut (le reste devient du pitch bend), sinon celle de toute la tenue
            const double until = set.bendRange > 0 ? std::min (q.end, q.begin + 0.12) : q.end;
            for (size_t f = firstFrameAfter (tr, (long long) (q.begin * fs)); f < tr.frames.size(); ++f)
            {
                const auto& r = tr.frames[f]; const double mid = ((double) r.at - 0.5 * r.span) / fs;
                if (mid > until || (double) r.at / fs > q.end + 0.002) break;
                if (mid < q.begin || r.clarity < 0.75f) continue;
                for (int m = (int) std::floor (r.midi), k = 0; k < 2; ++k, ++m)
                    if (m >= 0 && m < 128) { score[m] += r.clarity * r.clarity * std::max (0.0f, 1.0f - std::abs (r.midi - (float) m) / 0.6f); count[m] += std::abs (r.midi - (float) m) < 0.5f; }
            }
            int best = q.note; for (int m = 0; m < 128; ++m) if (score[m] > score[best]) best = m;
            if (best != q.note && count[best] >= 3 && score[best] > 1.5f * score[q.note]) q.note = best;
            q.support = count[q.note];
        }
        // premiere estimation corrigee aussitot par le suivi : une seule note, des le coup de mediator
        for (size_t i = 0; i + 1 < seg.size();)
        {
            auto& a = seg[i]; auto& b = seg[i + 1]; const double len = a.end - a.begin;
            const bool linked = ! b.picked && b.begin - a.end < 0.004;
            if (linked && (a.note == b.note || (len < shortNote && a.support < 3)))
            {
                if (a.note != b.note) a.note = b.note;
                a.end = b.end; a.support = std::max (a.support, b.support); seg.erase (seg.begin() + (long) i + 1);
            }
            else ++i;
        }
        // notes de passage d'un slide, ou corde relachee juste avant le coup suivant
        for (size_t i = 1; i < seg.size();)
        {
            auto& q = seg[i]; const double len = q.end - q.begin;
            if (! q.picked && len < shortNote)
            {
                const bool next = i + 1 < seg.size() && ! seg[i + 1].picked && seg[i + 1].begin - q.end < 0.004;
                if (next) { const double mid = 0.5 * (q.begin + q.end); seg[i + 1].begin = mid; if (q.begin - seg[i - 1].end < 0.004) seg[i - 1].end = mid; }
                seg.erase (seg.begin() + (long) i);
                if (next && i < seg.size() && seg[i].note == seg[i - 1].note) { seg[i - 1].end = seg[i].end; seg.erase (seg.begin() + (long) i); }
            }
            else ++i;
        }
    }

    // fin des notes : la corde est etouffee (le niveau tombe et ne remonte pas avant la note suivante) ; velocite : crete du debut
    void ends()
    {
        const double dt = (double) cell / fs;
        for (size_t i = 0; i < seg.size(); ++i)
        {
            auto& q = seg[i]; const bool tied = i + 1 < seg.size() && ! seg[i + 1].picked && seg[i + 1].begin - q.end < 0.004;     // hammer-on, slide : notes liees
            float peak = 0.0f; const auto a = (size_t) std::lround (std::max (0.0, q.begin) * fs / ms), b = std::min (crest.size(), (size_t) (std::min (q.begin + 0.050, q.end) * fs / ms) + 1);
            for (size_t k = a; k < b; ++k) peak = std::max (peak, crest[k]);
            const float v = std::sqrt (std::clamp ((20.0f * std::log10 (peak + 1e-6f) - set.sensDb) / 36.0f, 0.0f, 1.0f));
            q.velocity = std::clamp ((int) std::lround (100.0f + (1.0f + 126.0f * v - 100.0f) * std::clamp (set.dyn, 0.0f, 1.0f)), 1, 127);
            // en remontant depuis la fin : le dernier instant ou la corde sonnait encore a moins de 8 dB de son niveau des 80 ms precedentes
            // (notes liees : seulement un vrai silence entre les deux)
            const float fall = tied ? 16.0f : 8.0f;
            const long long first = (long long) ((q.begin + 0.040) / dt), last = std::min ((long long) level.size() - 1, (long long) (q.end / dt) - 3);
            auto sounds = [&] (long long t)
            {
                float before = -120.0f; for (long long k = t; k >= std::max (first, t - 20); --k) before = std::max (before, level[(size_t) k]);
                return level[(size_t) t] > before - fall && level[(size_t) t] > set.sensDb - 14.0f;
            };
            long long t = last;
            while (t > first)
            {
                if (! sounds (t)) { --t; continue; }
                long long u = t; while (u > first && t - u < 8 && sounds (u - 1)) --u;
                if (t - u >= 8 || u <= first) break;
                t = u - 1;                                          // bruit bref (32 ms au plus) : le mediator touche la corde avant le coup suivant
            }
            // la note s'arrete quand le son a baisse de 12 dB : tout de suite pour une corde etouffee, plus tard pour un palm mute qui s'eteint
            if (t < last - (tied ? 8 : 0))
            {
                float top = level[(size_t) t]; long long u = t;
                for (long long k = t; k > std::max (first, t - 20); --k) if (level[(size_t) k] > top) { top = level[(size_t) k]; u = k; }
                while (u < last && level[(size_t) u] > top - 12.0f) ++u;
                q.end = std::max (q.begin + 0.040, std::min (q.end - 0.004, ((double) u + 1.0) * dt));
            }
            else if (! tied && i + 1 < seg.size()) q.end = std::max (q.begin + 0.020, std::min (q.end, seg[i + 1].begin - 0.004));      // coup suivant : les deux notes ne se touchent pas
            if (i + 1 < seg.size()) q.end = std::min (q.end, seg[i + 1].begin);
        }
    }

    // pitch bend d'une note : hauteur mesuree, sans les ecarts inaudibles, reduite a quelques points relies par des droites
    void curve (const Trace& tr, const Seg& q, Transcription& out, float& last) const
    {
        std::vector<Transcription::Bend> c; const float range = (float) set.bendRange;
        for (size_t f = firstFrameAfter (tr, (long long) (q.begin * fs)); f < tr.frames.size(); ++f)
        {
            const auto& r = tr.frames[f]; const double mid = ((double) r.at - 0.5 * r.span) / fs;
            if (mid > q.end - 0.004) break;                          // le point de depart de la note suivante est pose 2 ms avant elle
            const float z = r.midi - (float) q.note;
            if (mid < q.begin + 0.004 || r.clarity < 0.75f || std::abs (z) > range + 0.5f) continue;
            c.push_back ({ mid, std::clamp (z, -range, range), true });
        }
        std::stable_sort (c.begin(), c.end(), [] (const auto& a, const auto& b) { return a.time < b.time; });       // fenetres d'analyse de longueurs differentes
        // mediane sur 5 mesures (20 ms) : une mesure fausse isolee ne laisse pas de trace
        std::vector<float> m (c.size());
        for (size_t i = 0; i < c.size(); ++i)
        {
            float t[5]; int k = 0; for (long d = -2; d <= 2; ++d) if ((long) i + d >= 0 && (long) i + d < (long) c.size()) t[k++] = c[(size_t) ((long) i + d)].semis;
            std::nth_element (t, t + k / 2, t + k); m[i] = t[k / 2];
        }
        // note tenue sans bend ni vibrato (moins de 20 centiemes de demi-ton, hors attaque et relachement) : aucun point, plus simple a retoucher
        float most = 0.0f; const double edge = std::min (0.030, 0.25 * (q.end - q.begin));
        for (size_t i = 0; i < c.size(); ++i)
        {
            if (c[i].time > q.begin + edge && c[i].time < q.end - edge) most = std::max (most, std::abs (m[i]));
            const float d = std::abs (m[i]) / 0.10f; c[i].semis = d < 1.0f ? m[i] * d * d * (3.0f - 2.0f * d) : m[i];
        }
        const double before = std::max (0.0, q.begin - 0.002);
        if (c.empty() || most < 0.20f) { if (std::abs (last) > 0.001f) out.bends.push_back ({ before, 0.0f, false }); last = 0.0f; return; }
        // points utiles seulement (ecart de 5 centiemes de demi-ton au plus)
        std::vector<char> keep (c.size(), 0); keep.front() = keep.back() = 1;
        std::vector<std::pair<size_t, size_t>> todo { { 0, c.size() - 1 } };
        while (! todo.empty())
        {
            const auto [a, b] = todo.back(); todo.pop_back(); if (b < a + 2) continue;
            float worst = 0.05f; size_t w = 0;
            for (size_t i = a + 1; i < b; ++i)
            {
                const float u = (float) ((c[i].time - c[a].time) / std::max (1e-6, c[b].time - c[a].time)), d = std::abs (c[i].semis - (c[a].semis + u * (c[b].semis - c[a].semis)));
                if (d > worst) { worst = d; w = i; }
            }
            if (w > 0) { keep[w] = 1; todo.push_back ({ a, w }); todo.push_back ({ w, b }); }
        }
        out.bends.push_back ({ before, c.front().semis, false });
        for (size_t i = 0; i < c.size(); ++i) if (keep[i] && c[i].time > before + 0.003) out.bends.push_back (c[i]);
        out.bends.back().ramp = false; last = out.bends.back().semis;
    }

    void write (const Trace& tr, Transcription& out)
    {
        const int tp = Tracker::effectiveTranspose (set); float last = 0.0f;
        for (auto& q : seg)
        {
            if (set.bendRange > 0) curve (tr, q, out, last);
            out.notes.push_back ({ q.begin, q.end, std::clamp (q.note + tp, 0, 127), q.velocity });
        }
        if (set.bendRange > 0 && std::abs (last) > 0.001f) out.bends.push_back ({ seg.back().end + 0.002, 0.0f, false });
    }
};
} // namespace omi
