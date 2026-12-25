#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <vector>
#include "OmiEarly.h"
#include "OmiModel.h"

//==============================================================================
// OMI (NINE HANDS | DSP) - convertisseur guitare -> MIDI monophonique.
// Detection de hauteur pensee pour les accordages tres graves (7 / 8 cordes, jusqu'a ~25 Hz) :
//  1. pre-traitement : passe-haut 18 Hz, passe-bas 6e ordre a 1,4 kHz (retire les harmoniques aigues qui trompent l'analyse),
//     decimation vers ~8-9 kHz ;
//  2. coups de mediator : cherches par l'energie, les aigus et 7 bandes a la fois (toutes les 45 ms au plus) ; le mediator touche
//     souvent la corde avant de la pincer : le vrai coup, plus fort, remplace ce contact ;
//  3. decision rapide : pendant les 50 ms qui suivent un coup, seule la partie qui le suit est analysee, toutes les 2 ms, et un petit
//     reseau (OmiEarly.h, OmiModel.h) dit des que la hauteur est sure : une note grave sort en une a deux periodes ;
//  4. montee de hauteur a l'attaque : une corde grave et detendue part trop haut puis redescend. Omi apprend cette montee pour chaque
//     zone du manche pendant le jeu et la retire : la note est juste tout de suite et le pitch bend ne suit que les vrais bends ;
//  5. note tenue : ressemblance de la corde avec elle-meme (NSDF) toutes les 4 ms, fenetre propre a chaque decalage, correction
//     d'octave prudente, mediane glissante et hysteresis ; une analyse ratee ne coupe jamais la note ;
//  6. bends : la hauteur est suivie par un filtre position / vitesse qui rattrape le retard de la mesure ;
//  7. meme note rejouee : il faut que la vibration grave soit rompue par le coup, sinon c'est un bruit de main ;
//  8. power chords : deux peignes (fondamentale et quinte) reconnaissent l'accord et donnent sa fondamentale.
// Aucune allocation, aucun verrou : tout est dimensionne dans prepare().
//==============================================================================
namespace omi
{
struct Biquad
{
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void lowpass (double fs, double fc, double q)  { set (fs, fc, q, true); }
    void highpass (double fs, double fc, double q) { set (fs, fc, q, false); }
    void set (double fs, double fc, double q, bool lp)
    {
        const double w = 2.0 * 3.14159265358979323846 * fc / fs, c = std::cos (w), s = std::sin (w), al = s / (2.0 * q);
        const double a0 = 1.0 + al;
        if (lp) { b0 = (float) ((1 - c) / 2 / a0); b1 = (float) ((1 - c) / a0); b2 = b0; }
        else    { b0 = (float) ((1 + c) / 2 / a0); b1 = (float) (-(1 + c) / a0); b2 = b0; }
        a1 = (float) (-2 * c / a0); a2 = (float) ((1 - al) / a0);
    }
    void reset() { z1 = z2 = 0; }
    inline float process (float x)
    {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

//==============================================================================
// Attaques multibandes : 7 bandes d'une octave (110 Hz a 6,5 kHz). Un coup de mediator fait monter plusieurs bandes a la fois
// par rapport a leur maximum des 30 ms precedentes, meme sur une corde qui sonne encore aussi fort ; le battement d'une corde
// grave (une impulsion par periode) ne depasse pas ce maximum. Une mesure par milliseconde.
struct PickDetector
{
    static constexpr int bands = 7, histLen = 40, gap = 4, memory = 30;      // ms
    struct Band { float b0 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0; inline float process (float x) { const float y = b0 * x + z1; z1 = -a1 * y + z2; z2 = -b0 * x - a2 * y; return y; } };

    void prepare (double sampleRate)
    {
        fs = (float) sampleRate; blockLen = std::max (1, (int) (0.001f * fs)); coef = 1.0f - std::exp (-1.0f / (0.0025f * fs));
        static const float fc[bands] = { 110.0f, 220.0f, 440.0f, 880.0f, 1760.0f, 3500.0f, 6500.0f };
        for (int i = 0; i < bands; ++i)
        {
            const double w = 2.0 * 3.14159265358979323846 * fc[i] / fs, al = std::sin (w) / 2.4, a0 = 1.0 + al;
            band[i].b0 = (float) (al / a0); band[i].a1 = (float) (-2.0 * std::cos (w) / a0); band[i].a2 = (float) ((1.0 - al) / a0);
        }
        reset();
    }
    void reset()
    {
        for (auto& b : band) b.z1 = b.z2 = 0.0f;
        for (int i = 0; i < bands; ++i) { energy[i] = block[i] = 0.0f; for (auto& v : hist[i]) v = 0.0f; }
        count = 0; pos = 0; age = 1 << 20; armed = true;
    }
    bool process (float x)
    {
        for (int i = 0; i < bands; ++i) { const float y = band[i].process (x); energy[i] += (y * y - energy[i]) * coef; block[i] = std::max (block[i], energy[i]); }
        if (age < (1 << 28)) ++age;
        if (++count < blockLen) return false;
        count = 0; pos = (pos + 1) % histLen;
        float sum = 0.0f;
        for (int i = 0; i < bands; ++i)
        {
            hist[i][pos] = block[i]; block[i] = energy[i];
            if (i < 2) continue;                                     // les deux bandes graves fluctuent trop avec la periode
            float mx = 0.0f;
            for (int k = gap; k < gap + memory; ++k) mx = std::max (mx, hist[i][(pos - k + histLen) % histLen]);
            sum += std::clamp (std::log10 ((hist[i][pos] + 5.0e-6f) / (mx + 5.0e-6f)), 0.0f, 1.2f);
        }
        const float score = sum / (float) (bands - 2);
        if (score < 0.6f * threshold) armed = true;
        if (armed && score > threshold && age > (int) (0.045f * fs)) { armed = false; age = 0; return true; }
        return false;
    }
private:
    static constexpr float threshold = 0.12f;                        // montee moyenne : +1,2 dB sur les 5 bandes
    Band band[bands]; float energy[bands] {}, block[bands] {}, hist[bands][histLen] {};
    float fs = 48000.0f, coef = 0.0f; int blockLen = 48, count = 0, pos = 0, age = 1 << 20; bool armed = true;
};

//==============================================================================
// Montee de hauteur a l'attaque : une corde detendue se tend sous le coup de mediator, puis revient. La montee suit l'energie de
// vibration : hauteur mesuree = note + accord + k x energie. k et l'accord sont appris pendant que les notes s'eteignent, par zone
// de hauteur (donc par corde), puis retires des l'attaque suivante. Tant que rien n'est appris, une montee moyenne est utilisee.
struct AttackGlide
{
    // nouvelle lecture : la note en cours est oubliee, ce qui a ete appris sur les cordes est garde
    void restart() { count = 0; attackPartUsed = 0; }

    // energie d'une nouvelle attaque : reference des coups forts, oubliee lentement
    void hit (float energy) { loudest = std::max (loudest * 0.995f, energy); }
    // mesure qui a decide de la note, avec sa part d'attaque
    void attack (float pitch, float energy, float part) { attackPitch = pitch; attackEnergy = energy; attackPartUsed = part; }
    // une mesure pendant la tenue ; un saut (hammer-on, slide) termine la note en cours
    void add (float pitch, float energy)
    {
        if (count > 0 && std::abs (pitch - pitches[count - 1]) > 0.30f) learn();
        if (count < maxPoints) { pitches[count] = pitch; energies[count] = energy; ++count; }
    }

    // ecart d'accord de la corde avec le La 440 (demi-tons)
    float tuning (float pitch) const { float k, o; solve (pitch, k, o); return o; }
    // montee a retirer (demi-tons) ; part = 1 au tout debut de la note, 0 apres trois periodes : la montee y est plus forte que la
    // loi en energie, elle est donc apprise a part
    float lift (float pitch, float energy, float part) const
    {
        float k, o; solve (pitch, k, o);
        const float x = std::clamp (pitch - (float) lowest, 0.0f, (float) zones - 1.001f); const int i = (int) x; const float f = x - (float) i;
        const float er = std::max (loudest, 1.0e-9f), b = 0.5f * er * er;
        const float ye = zone[i].aye + f * (zone[i + 1].aye - zone[i].aye), ee = zone[i].aee + f * (zone[i + 1].aee - zone[i].aee);
        const float ka = std::clamp ((1.18f * k * b + ye) / (b + ee), 0.5f * k, 1.6f / er);
        return std::min (1.6f, (k + part * (ka - k)) * energy);
    }

    // fin d'une note : ses mesures affinent k et l'accord des zones voisines, sauf si elle contenait un bend ou un slide
    void learn()
    {
        if (count >= 7)
        {
            const int m = std::max (3, count / 3); float k, o; solve (pitches[count - 1], k, o);
            auto rest = [&] (int from) { float v = 0; for (int i = from; i < from + m; ++i) v += pitches[i] - k * energies[i]; return v / (float) m; };
            const float last = rest (count - m), first = rest (0), note = std::round (last - o);
            float step = 0; for (int i = 1; i < count; ++i) step = std::max (step, std::abs (pitches[i] - pitches[i - 1]));
            if (std::abs (first - last) < 0.40f && std::abs (last - o - note) < 0.42f && step < 0.30f)
            {
                float w = 0, e = 0, ee = 0, y = 0, ye = 0; const float g = 1.0f / (float) std::max (count, 15);
                for (int i = 0; i < count; ++i) { const float d = pitches[i] - note; w += g; e += g * energies[i]; ee += g * energies[i] * energies[i]; y += g * d; ye += g * d * energies[i]; }
                for (int i = 0; i < zones; ++i)
                {
                    const float d = ((float) (lowest + i) - note) / 2.0f, q = std::exp (-0.5f * d * d); if (q < 0.02f) continue;
                    const float keep = 1.0f - 0.08f * q; auto& s = zone[i];
                    s.w = s.w * keep + q * w; s.e = s.e * keep + q * e; s.ee = s.ee * keep + q * ee; s.y = s.y * keep + q * y; s.ye = s.ye * keep + q * ye;
                    if (attackPartUsed > 0.4f && attackEnergy > 0.25f * loudest && std::abs (attackPitch - note - o - k * attackEnergy * 0.5f) < 1.5f)
                    {
                        const float ya = (attackPitch - note - o - (1.0f - attackPartUsed) * k * attackEnergy) / attackPartUsed;
                        s.aye = s.aye * (1.0f - 0.15f * q) + q * ya * attackEnergy; s.aee = s.aee * (1.0f - 0.15f * q) + q * attackEnergy * attackEnergy;
                    }
                }
                offsetWeight = std::min (offsetWeight + w, 60.0f);
                offset = std::clamp (offset + (y - k * e - offset * w) / (offsetWeight + 10.0f), -0.40f, 0.40f);
            }
        }
        attackPartUsed = 0; count = 0;
    }

private:
    static constexpr int lowest = 24, zones = 61, maxPoints = 160;
    struct Zone { float w = 0, e = 0, ee = 0, y = 0, ye = 0, aye = 0, aee = 0; } zone[zones];    // sommes ponderees de la droite hauteur / energie
    float loudest = 0.0f, offset = 0.0f, offsetWeight = 0.0f;                               // offset : accord moyen de toute la guitare
    float pitches[maxPoints] {}, energies[maxPoints] {}; int count = 0;                      // note en cours
    float attackPitch = 0, attackEnergy = 0, attackPartUsed = 0;

    // montee d'un coup fort avant tout apprentissage (demi-tons) : les cordes graves montent le plus
    static float usual (float pitch) { return pitch < 40.0f ? 0.40f : pitch < 52.0f ? 0.40f - (0.40f - 0.16f) / 12.0f * (pitch - 40.0f) : std::max (0.04f, 0.16f - 0.010f * (pitch - 52.0f)); }
    // droite hauteur = o + k x energie de la zone, retenue vers la montee moyenne et l'accord moyen
    void solve (float pitch, float& k, float& o) const
    {
        const float x = std::clamp (pitch - (float) lowest, 0.0f, (float) zones - 1.001f); const int i = (int) x; const float f = x - (float) i, er = std::max (loudest, 1.0e-9f);
        auto mix = [&] (float Zone::* m) { return zone[i].*m + f * (zone[i + 1].*m - zone[i].*m); };
        const float a0 = 3.0f, b0 = 0.6f * er * er, kp = usual (pitch) / er;
        const float w = mix (&Zone::w) + a0, e = mix (&Zone::e), ee = mix (&Zone::ee) + b0, y = mix (&Zone::y) + a0 * offset, ye = mix (&Zone::ye) + b0 * kp;
        const float det = w * ee - e * e;
        k = std::clamp ((w * ye - e * y) / det, 0.0f, 1.3f / er); o = std::clamp ((y - k * e) / w, -0.45f, 0.45f);
    }
};

//==============================================================================
struct Settings
{
    float sensDb = -48.0f;    // seuil de detection (niveau crete d'entree, dBFS)
    float dyn = 0.7f;         // 0 = velocite fixe (100), 1 = toute la dynamique du jeu
    int   bendRange = 0;      // 0 = chromatique (pas de pitch bend), sinon plage en demi-tons
    int   transpose = 0;      // demi-tons
    int   feel = 1;           // 0 rapide, 1 normal, 2 stable
    int   channel = 1;        // 1-16
    float lowestHz = 25.0f;   // note la plus grave suivie
    int   minOut = 23;        // note MIDI la plus grave envoyee (-1 = libre) : si la corde la plus grave (lowestHz), transposee,
                              // tombe en dessous, TOUTES les notes montent d'une octave (l'ordre des cordes est garde)
                              // (tessiture du VST recepteur : B0 = 23 basse 5 cordes, E1 = 28 basse 4 cordes)
    bool  octaveHold = true;  // la meme note jouee a l'octave par-dessus une note qui sonne encore : la premiere est gardee
    bool  active = true;
};

// evenement MIDI produit (le processeur le place dans le MidiBuffer)
struct Event { enum Type { NoteOn, NoteOff, Bend, Rpn } type; int sample, a, b; };

// ce que le suivi a mesure : releve seulement pendant la conversion d'une prise enregistree (OmiTranscribe.h), jamais en jeu
struct Trace
{
    struct Frame { long long at; float midi, clarity, span; };                 // hauteur sans la montee d'attaque ni l'ecart d'accord ; span : duree analysee
    struct Start { long long at, attack; int note; float pitch; bool picked; };     // attack : instant du coup de mediator (picked) ; positions en echantillons
    std::vector<Frame> frames; std::vector<Start> starts; std::vector<long long> stops;
};

class Tracker
{
public:
    static constexpr int ringSize = 8192;          // ~0,9 s a 9 kHz
    static constexpr int hop = 32;                 // une analyse toutes les ~4 ms
    static constexpr int maxEvents = 64;

    void prepare (double sampleRate)
    {
        fs = sampleRate;
        decim = std::max (1, (int) std::floor (fs / 8000.0));
        fsd = fs / decim;
        picks.prepare (fs);
        hp.highpass (fs, 18.0, 0.707); hfHp.highpass (fs, 1800.0, 0.707);
        const double qs[3] = { 0.5176, 0.7071, 1.9319 };          // Butterworth 6e ordre
        for (int i = 0; i < 3; ++i) lp[i].lowpass (fs, 1400.0, qs[i]);
        reset();
    }

    void reset()
    {
        picks.reset(); hfHp.reset(); hfE = hfBlock = hfPrev = enPrev = enBlock = enSince = 0.0f; hfCount = 0;
        std::fill (std::begin (hfHist), std::end (hfHist), 0.0f);
        std::fill (std::begin (enHist), std::end (enHist), 0.0f);
        std::fill (std::begin (envHist), std::end (envHist), -120.0f);
        std::fill (std::begin (recentNotes), std::end (recentNotes), 0.0f);
        std::fill (std::begin (lastPeriods), std::end (lastPeriods), 0.0f);
        isChord = heldChord = deferred = false; ringRoot = -1; sinceOnsetDec = 1 << 24; prevPeriod = energyBefore = lastRaw = 0.0f;
        hp.reset(); for (auto& f : lp) f.reset();
        std::memset (ring, 0, sizeof (ring));
        writePos = 0; decCount = 0; hopCount = 0;
        env = 0.0f; fastE = 0.0f; envDb = -120.0f; gateOpen = false; gateLowTime = 0;
        onsetFlag = false; onsetPeak = -120.0f; onsetAge = 1 << 20;
        histCount = 0; candNote = -1; candCount = 0;
        note = -1; sentNote = -1; lastBend = 8192; bendP = bendV = bendLead = jumpZ = 0.0f; bendJump = bendOver = 0; clock = noteStart = bendClock = 0;
        detectedMidi = -1.0f; clarity = 0.0f; rpnSentFor = -1;
        glide.restart();
    }

    // processus : x = entree mono, n echantillons ; les evenements sont ajoutes a ev (nEv)
    void process (const float* x, int n, const Settings& s, Event* ev, int& nEv)
    {
        nEv = 0;
        if (! s.active)
        {
            if (sentNote >= 0) stopNote (0, s, ev, nEv);
            note = -1; candNote = -1; candCount = 0; histCount = 0;
        }
        else if (rpnSentFor != s.bendRange && s.bendRange > 0)
        {
            push (ev, nEv, { Event::Rpn, 0, s.channel, s.bendRange });
            rpnSentFor = s.bendRange;
        }

        const float relCoef = std::exp (-1.0f / (0.060f * (float) fs));   // enveloppe : attaque immediate, retombee 60 ms
        const float fastCoef = std::exp (-1.0f / (0.004f * (float) fs));    // energie rapide (4 ms)
        const float hfCoef = 1.0f - std::exp (-1.0f / (0.0015f * (float) fs));
        const int hfLen = (int) (0.0025 * fs);
        for (int i = 0; i < n; ++i)
        {
            const float in = x[i]; ++clock;
            const float a = std::abs (in);
            env = a > env ? a : env * relCoef;
            fastE = fastE * fastCoef + in * in * (1.0f - fastCoef);
            // coup de mediator : energie, aigus (> 1,8 kHz) ou plusieurs bandes a la fois au-dessus de leur maximum recent (45 ms,
            // plus long que la periode de la corde la plus grave : une corde grave qui sonne ne declenche pas)
            const float h = hfHp.process (in);
            hfE += (h * h - hfE) * hfCoef;
            hfBlock = std::max (hfBlock, hfE); enBlock = std::max (enBlock, fastE);
            if (++hfCount >= hfLen)
            {
                hfCount = 0;
                for (int k = recent + 1; k > 0; --k) { hfHist[k] = hfHist[k - 1]; enHist[k] = enHist[k - 1]; }
                hfHist[0] = hfBlock; hfBlock = hfE; enHist[0] = enBlock; enBlock = fastE;
                hfPrev = enPrev = 0.0f;
                for (int k = 1; k <= recent; ++k) { hfPrev = std::max (hfPrev, hfHist[k]); enPrev = std::max (enPrev, enHist[k]); }
            }
            const bool energyOnset = fastE > 1.7f * enPrev + 1.0e-9f;
            const bool brightOnset = hfE > 2.0f * hfPrev + 1.0e-10f;
            const bool bandsOnset  = picks.process (in);
            // le mediator touche souvent la corde 5 a 30 ms avant de la pincer : un coup plus fort qui suit ce contact le remplace
            const bool realign = onsetAge > (int) (0.008 * fs) && onsetAge <= (int) (0.045 * fs) && (onsetFlag || (brightOnset && hfE > 2.5f * hfPrev))
                                 && ((energyOnset && fastE > 3.0f * enSince) || brightOnset);
            enSince = std::min (enSince, fastE);
            if (env > 1.0e-3f && (((energyOnset || brightOnset || bandsOnset) && onsetAge > (int) (0.045 * fs)) || realign))
            {
                enSince = fastE; deferred = false;
                std::fill (std::begin (lastPeriods), std::end (lastPeriods), 0.0f);
                prevPeriod = note >= 0 ? notePeriod * std::pow (2.0f, -bendP / 12.0f) : 0.0f;
                double e = 0; for (int b = 16; b < 16 + 200; ++b) e += (double) at (b) * at (b);
                energyBefore = (float) (e / 200);
                onsetFlag = true; onsetAge = 0; onsetPeak = -120.0f; candNote = -1; candCount = 0; ringRoot = -1;
                sinceOnsetDec = (int) (0.004 * fsd);                 // l'attaque a commence ~4 ms avant d'etre reconnue
            }
            ++onsetAge;
            if (onsetAge < (int) (0.030 * fs)) onsetPeak = std::max (onsetPeak, toDb (env));

            float y = hp.process (in);
            for (auto& f : lp) y = f.process (y);
            if (++decCount >= decim)
            {
                decCount = 0;
                ring[writePos] = y;
                writePos = (writePos + 1) & (ringSize - 1);
                if (sinceOnsetDec < (1 << 24)) ++sinceOnsetDec;
                if (onsetFlag && ! deferred && s.active && (sinceOnsetDec & 15) == 0 && sinceOnsetDec >= 32 && sinceOnsetDec < (int) (earlyLimit * fsd))
                    early (i, s, ev, nEv);
                if (++hopCount >= hop)
                {
                    hopCount = 0;
                    analyse (i, s, ev, nEv);
                }
            }
        }
    }

    // transposition reellement appliquee : si la corde la plus grave, transposee, tombe sous la tessiture du VST (minOut),
    // tout le jeu monte d'une octave ; jamais note par note (sinon la corde de D sortirait plus grave que celle de G)
    static int effectiveTranspose (const Settings& s)
    {
        int t = s.transpose;
        if (s.minOut >= 0)
        {
            const int lowMidi = (int) std::lround (69.0f + 12.0f * std::log2 (s.lowestHz / 440.0f));
            while (lowMidi + t < s.minOut) t += 12;
        }
        return t;
    }

    Trace* trace = nullptr;                            // conversion d'une prise : ou noter les mesures (nul en jeu)

    // informations pour l'ecran (lues par l'interface)
    float detectedMidi = -1.0f, clarity = 0.0f, envDb = -120.0f;
    int sentNote = -1, lastVelocity = 0, lastBend = 8192;
    bool gateOpen = false;

private:
    static constexpr double earlyLimit = 0.050;          // decision rapide : pendant les 50 ms qui suivent l'attaque
    static constexpr float chordEnergy = 0.4f;          // deux ou trois cordes sonnent : energie ramenee a une seule corde

    static float toDb (float a) { return a > 1.0e-6f ? 20.0f * std::log10 (a) : -120.0f; }
    static void push (Event* ev, int& nEv, Event e) { if (nEv < maxEvents) ev[nEv++] = e; }
    inline float at (int back) const { return ring[(writePos - 1 - back) & (ringSize - 1)]; }
    inline float at (float back) const { const int i = (int) back; const float f = back - (float) i, a = at (i); return a + f * (at (i + 1) - a); }
    float pitchOf (float period) const { return 69.0f + 12.0f * std::log2 ((float) fsd / period / 440.0f); }
    int heldPitch() const { return note + (int) std::lround (bendP); }                              // la corde peut etre en plein bend

    // ------------------------------------------------------------------ decision rapide apres une attaque
    // part = 1 pendant deux periodes, 0 apres trois : la montee de hauteur y suit une loi a part (AttackGlide)
    static float attackPart (float sinceOnset, float period) { return std::clamp (3.0f - sinceOnset / std::max (1.0f, period), 0.0f, 1.0f); }

    void early (int sample, const Settings& s, Event* ev, int& nEv)
    {
        if (toDb (env) >= s.sensDb) { gateOpen = true; gateLowTime = 0; }
        if (! gateOpen) return;
        EarlyCand c[Early::maxCand];
        const int since = sinceOnsetDec + 8, k = earlyScan.run ([this] (int b) { return at (b); }, since, fsd, s.lowestHz, prevPeriod, recentNotes, energyBefore, c);
        if (k == 0) return;
        int best = 0; float sure = -1.0f;
        for (int q = 0; q < k; ++q)
        {
            int steady = 0;
            for (float p : lastPeriods) { if (p > 0 && std::abs (12.0f * std::log2 (p / c[q].tau)) < 0.35f) ++steady; else break; }
            c[q].f[Early::iSteady] = steady * 0.25f;
            const float p = EarlyModel::confidence (c[q].f); if (p > sure) { sure = p; best = q; }
        }
        for (int h = 3; h > 0; --h) lastPeriods[h] = lastPeriods[h - 1];
        lastPeriods[0] = c[0].tau;

        // Fast, Normal, Stable : confiance demandee ; elle baisse apres 30 ms
        static constexpr float asked[3] = { 0.95f, 0.98f, 0.99f };
        const float t = (float) (sinceOnsetDec / fsd), th = asked[std::clamp (s.feel, 0, 2)];
        if (sure < (t < 0.030f ? th : std::max (0.55f, th - (t - 0.030f) * 14.0f))) return;

        float T = c[best].tau; const float residue = c[best].f[Early::iChord];
        lastTau = T; clarity = std::max (c[best].r, sure * 0.9f);
        isChord = c[best].r < 0.75f && residue >= 0.0f && residue < 0.20f && residue < 0.4f * (1.0f - c[best].r);
        // fondamentale + quinte = harmoniques 2 et 3 d'une note une octave plus bas : si cette note est jouable, attendre de voir sa periode
        if (isChord && 2.0f * T <= (float) (fsd / (s.lowestHz * 0.965f)) && c[best].f[Early::iDouble] < -0.99f) return;
        if (isChord) { T = refineChord (T, since); lastTau = T; }

        const float raw = pitchOf (T);
        const int w = std::min (since - (int) T, std::max ((int) (0.012 * fsd), (int) (0.8f * T))) + (int) T;
        double e = 0; for (int i = 0; i < w; ++i) e += (double) at (i) * at (i);
        const float energy = (float) (e / w) * (isChord ? chordEnergy : 1.0f); lastRaw = raw; glide.hit (energy);
        const float part = attackPart ((float) since, T), midi = raw - glide.lift (raw, energy, part) - glide.tuning (raw);
        const int n = (int) std::lround (midi);
        // hauteur entre deux demi-tons : la mesure n'est pas encore posee, attendre un peu (deux periodes au plus)
        if (std::abs (midi - (float) n) > 0.33f && t < std::max (0.034f, 2.0f * T / (float) fsd)) return;
        if (s.octaveHold && note >= 0 && (n == note + 12 || n == note + 24)) { deferred = true; return; }       // la premiere corde sonne-t-elle encore ? voir analyse()
        if (note >= 0)
        {
            float coh, ratio; continuity (coh, ratio);
            const bool same = n == heldPitch(), quiet = ratio < (same ? 0.4f : 0.10f), notPicked = ! picked (same, coh, ratio);
            // l'energie baisse : ce n'est peut-etre que le mediator qui touche la corde avant de la pincer -> attendre le vrai coup
            if (! notPicked && ratio < 0.9f && t < 0.036f) return;
            if (notPicked && quiet && t < 0.046f) return;                                      // la corde n'a peut-etre pas fini de partir
            if (notPicked) { onsetFlag = false; candNote = note; candCount = 0; return; }
            if (! heldChord && n == note + 7) ringRoot = note;
        }
        onsetFlag = false; histCount = 0;
        if (sentNote >= 0) stopNote (sample, s, ev, nEv);
        startNote (n, midi, true, sample, s, ev, nEv);
        glide.attack (raw, energy, part);
    }

    // vrai coup de mediator ? non si la corde vient d'etre etouffee (l'energie s'effondre), ou si la meme note continue sans rupture
    // (bruit de frette, glisse)
    bool picked (bool same, float coh, float ratio) const
    {
        if (! same) return ratio >= 0.10f;
        if (ratio < 0.4f) return false;
        if (heldChord) return ! (coh > 0.92f && ratio < 1.2f);
        return ! ((coh > 0.88f && ratio < 1.15f) || (coh > 0.92f && ratio < 1.35f) || (coh > 0.96f && ratio < 1.9f));
    }

    // ------------------------------------------------------------------ analyse reguliere (toutes les 4 ms)
    void analyse (int sample, const Settings& s, Event* ev, int& nEv)
    {
        envDb = toDb (env);
        envHist[envPos] = envDb; envPos = (envPos + 1) & 31;
        // porte de niveau : ouverture au seuil SENS, fermeture 6 dB plus bas pendant 40 ms
        if (envDb >= s.sensDb) { gateOpen = true; gateLowTime = 0; }
        else if (envDb < s.sensDb - 6.0f)
        {
            gateLowTime += hop * decim;
            if (gateLowTime > (int) (0.040 * fs)) gateOpen = false;
        }

        if (! gateOpen || ! s.active)
        {
            if (sentNote >= 0) stopNote (sample, s, ev, nEv);
            if (note >= 0) glide.learn();
            if (trace != nullptr && note >= 0) trace->stops.push_back (clock);
            note = -1; candNote = -1; candCount = 0; histCount = 0; detectedMidi = -1.0f; clarity = 0.0f;
            onsetFlag = false;
            return;
        }

        if (onsetFlag && ! deferred && sinceOnsetDec < (int) (earlyLimit * fsd)) return;          // la decision rapide (early) s'en charge
        float f0 = 0.0f, clar = 0.0f;
        const bool ok = detect (s, f0, clar);
        clarity = clar;
        // jamais de coup perdu : si la hauteur reste floue ~55 ms apres l'attaque (rythmique etouffee), la meilleure estimation, sinon
        // la note precedente, est envoyee
        if (onsetFlag && note >= 0 && sinceOnsetDec > (int) (std::max (0.055, 2.1 / (double) s.lowestHz) * fsd) && (! ok || clar < 0.7f))
        {
            const int c = (ok && clar >= 0.5f) ? (int) std::lround (69.0f + 12.0f * std::log2 (f0 / 440.0f)) : note;
            onsetFlag = false; histCount = 0;
            if (sentNote >= 0) stopNote (sample, s, ev, nEv);
            startNote (c, (float) c, true, sample, s, ev, nEv);
            return;
        }
        if (onsetFlag && note >= 0 && notePeriod + 2 > lastTop) return;   // la meme note est peut-etre rejouee : attendre de voir sa periode
        const float minClarity = s.feel == 0 ? 0.65f : (s.feel == 1 ? 0.62f : 0.70f);
        if (! ok || clar < minClarity) return;                    // analyse ratee : la note en cours est tenue

        const float raw = 69.0f + 12.0f * std::log2 (f0 / 440.0f), energy = energyAt (lastTau) * (isChord ? chordEnergy : 1.0f);
        lastRaw = raw;
        if (onsetFlag || note < 0) glide.hit (energy);
        const float part = attackPart ((float) sinceOnsetDec, lastTau), midi = raw - glide.lift (raw, energy, part) - glide.tuning (raw);
        if (! onsetFlag && note >= 0 && clar > 0.85f && part < 0.35f) glide.add (raw, energy);
        if (trace != nullptr) trace->frames.push_back ({ clock, midi, clar, (lastTau + std::max (0.012f * (float) fsd, window * lastTau)) * (float) decim });

        // mediane glissante des dernieres estimations
        const int histLen = s.feel == 0 ? 3 : (s.feel == 1 ? 5 : 7);
        if (onsetFlag) histCount = 0;                             // nouvelle attaque : on repart de zero
        for (int k = std::min (histCount, histMax - 1); k > 0; --k) hist[k] = hist[k - 1];
        hist[0] = midi; histCount = std::min (histCount + 1, histMax);
        const int m = std::min (histCount, histLen);
        float tmp[histMax];
        std::copy (hist, hist + m, tmp);
        std::nth_element (tmp, tmp + m / 2, tmp + m);
        const float med = tmp[m / 2];
        // ecran : la note en cours ; une estimation passagere d'une autre note n'est affichee qu'une fois la note confirmee (startNote)
        if (note < 0 || s.bendRange > 0 || std::abs (med - (float) note) < 1.0f) detectedMidi = med;

        int confirm = s.feel == 0 ? 2 : (s.feel == 1 ? 3 : 5);
        if (clar >= 0.87f) confirm = std::max (1, confirm - 1);
        int c = (int) std::lround (med);

        // tenue d'octave : la note en cours sonne encore et l'on joue la meme note une ou deux octaves au-dessus ->
        // la premiere note est gardee (le melange des deux cordes reste periodique a la periode de la premiere)
        if (s.octaveHold && note >= 0 && (c == note + 12 || c == note + 24) && notePeriod > 0.0f)
        {
            const int pc = (int) std::lround (notePeriod);
            if (pc + 2 > lastTop) return;                         // periode de la premiere note pas encore visible : attendre
            float v = 0.0f;
            for (int d = -2; d <= 2; ++d) v = std::max (v, nsdf[pc + d]);
            // la premiere note sonne-t-elle encore ? le peigne a la periode de la nouvelle note efface celle-ci (et les harmoniques paires
            // de la premiere) : il reste les harmoniques impaires de la premiere si elle sonne encore
            const float odd = oddResidue (lastTau, pc);
            // si elle sonne encore, ce qui reste apres un peigne a sa periode est plus petit qu'apres un peigne a l'octave ; sinon ce
            // residu ne vient que de l'attaque et de la montee de hauteur de la nouvelle note
            const float seen = (float) (sinceOnsetDec < (1 << 20) ? sinceOnsetDec + 16 : 1 << 20);
            const float above = combResidue (lastTau, notePeriod, seen), below = combResidue (notePeriod, notePeriod, seen);
            const bool rings = v >= 0.80f && (below > 1.5f || above > (below < 0.026f ? 1.05f : 1.35f) * below);
            if (rings && onsetFlag && odd >= 0.07f) c = note;         // la corde grave vient d'etre rejouee (ses harmoniques impaires dominent)
            else if (rings && odd >= 0.014f && onsetFlag && sinceOnsetDec < (int) (0.062 * fsd)) { candCount = 0; return; }   // peut-etre en train d'etre etouffee
            else if (rings && odd >= 0.014f) { onsetFlag = false; candNote = note; candCount = 0; detectedMidi = (float) note; return; }
        }

        if (note < 0 || onsetFlag)
        {
            // nouvelle note : confirmation sur plusieurs analyses
            if (c == candNote) ++candCount; else { candNote = c; candCount = 1; }
            if (candCount >= confirm)
            {
                if (onsetFlag && note >= 0)
                {
                    float coh, ratio; continuity (coh, ratio);
                    if (! picked (c == heldPitch(), coh, ratio)) { onsetFlag = false; candNote = note; candCount = 0; return; }
                }
                if (onsetFlag && note >= 0 && ! heldChord && c == note + 7) ringRoot = note;   // quinte jouee sur une fondamentale qui sonne encore
                const bool retrig = onsetFlag;
                onsetFlag = false;
                if (sentNote >= 0 && (retrig || c != note)) stopNote (sample, s, ev, nEv);
                startNote (c, med, retrig, sample, s, ev, nEv);
            }
            return;
        }

        // une note est en cours
        const float dev = med - (float) note;
        const bool falling = envDb < envHist[(envPos + 32 - 20) & 31] - 8.0f;
        if (s.bendRange > 0) { followBend (midi, clar, falling, sample, s, ev, nEv); return; }
        if (std::abs (dev) < 0.6f) { candNote = note; candCount = 0; return; }   // hysteresis

        // changement de note sans attaque (hammer-on, pull-off, slide en mode chromatique) : la nouvelle hauteur doit tenir 12 a 16 ms en
        // Fast, 20 a 28 en Normal, 36 a 48 en Stable ; une fin de note (la corde s'eteint) ne fait pas changer de note
        if (falling || clar < 0.88f || underOctave (c)) { candNote = note; candCount = 0; return; }
        const int interval = std::abs (c - note);
        const bool octaveJump = interval == 12 || interval == 24 || interval == 19;
        const int hold = s.feel == 0 ? 3 : (s.feel == 1 ? 5 : 9);
        const int need = octaveJump ? hold * 2 : (interval == 1 ? hold + 1 + s.feel : hold);
        if (c == candNote) ++candCount; else { candNote = c; candCount = 1; }
        if (candCount >= need)
        {
            stopNote (sample, s, ev, nEv);
            startNote (c, med, false, sample, s, ev, nEv);
        }
    }

    // une note plus grave de 12, 19 ou 24 demi-tons sans attaque, alors que la periode de la note en cours est toujours nette : ce n'est
    // qu'une autre corde qui resonne dessous
    bool underOctave (int c) const
    {
        const int d = note - c; if (d != 12 && d != 19 && d != 24) return false;
        const int p = (int) std::lround (notePeriod * std::pow (2.0f, -bendP / 12.0f)); if (p < 3 || p + 2 > lastTop) return false;
        float v = 0.0f; for (int j = -2; j <= 2; ++j) v = std::max (v, nsdf[p + j]);
        return v > 0.80f;
    }

    // ------------------------------------------------------------------ pitch bend
    // note tenue sans bend : exactement juste ; au-dela de quelques cents (davantage juste apres l'attaque), la hauteur passe telle quelle
    float settled (float d) const
    {
        const float zone = 0.10f + 0.20f * std::exp (-(float) (clock - noteStart) / (0.08f * (float) fs)), x = std::abs (d) / zone;
        return x < 1.0f ? d * x * x * (3.0f - 2.0f * x) : d;
    }

    // la corde est suivie par un filtre position / vitesse : le retard de la mesure (0,9 periode) est rattrape pendant le mouvement
    void followBend (float midi, float clar, bool falling, int sample, const Settings& s, Event* ev, int& nEv)
    {
        const float z = midi - (float) note, dt = std::max (0.002f, (float) ((double) (clock - bendClock) / fs)); bendClock = clock;
        if (clar < 0.75f || falling) { bendV *= 0.7f; bendJump = 0; return; }                               // mesure floue ou corde etouffee : le bend est tenu
        auto moving = [] (float v) { const float x = std::clamp ((std::abs (v) - 4.0f) / 6.0f, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); };   // demi-tons par seconde
        const float predicted = bendP + bendV * dt, e = z - predicted;
        if (std::abs (e) > 0.7f)
        {
            // saut (hammer-on, slide rapide) ou mesure fausse : il doit se confirmer
            if (underOctave ((int) std::lround (midi))) { bendJump = 0; return; }
            bendJump = std::abs (z - jumpZ) < 0.6f ? bendJump + 1 : 1; jumpZ = z;
            if (bendJump < (std::abs (e) > 10.5f ? 8 : 2 + s.feel)) return;
            bendP = z; bendV = bendLead = 0.0f; bendJump = 0;
        }
        else
        {
            const float a = 0.35f + 0.17f * moving (bendV); bendJump = 0;
            bendP = predicted + a * e; bendV = std::clamp (bendV + 0.2f / dt * e, -40.0f, 40.0f);
        }
        const float range = (float) s.bendRange;
        if (std::abs (bendP) > range + 0.45f)
        {
            if (++bendOver < 3) return;
            stopNote (sample, s, ev, nEv);                                                                     // plus large que la plage : nouvelle note
            startNote ((int) std::lround (midi), midi, false, sample, s, ev, nEv);
            return;
        }
        bendOver = 0;
        bendLead += 0.5f * (bendV * moving (bendV) * 0.9f * 0.9f * lastTau / (float) fsd - bendLead);
        sendBend (std::clamp (settled (bendP + bendLead), -range, range), sample, s, ev, nEv);
    }

    // ------------------------------------------------------------------ hauteur : NSDF a fenetre par decalage + correction d'octave
    bool detect (const Settings& s, float& f0, float& clar)
    {
        const int tauMin = std::max (2, (int) std::floor (fsd / 1400.0));
        const int tauMax = std::min (maxLag - 2, (int) std::ceil (fsd / std::max (20.0f, s.lowestHz * 0.97f)));
        const int wMin = (int) (0.012 * fsd);
        // copie lineaire des derniers echantillons (le plus recent en dernier)
        const int need = std::min (ringSize - 1, (int) (tauMax * window) + tauMax + 8 + wMin);
        for (int i = 0; i < need; ++i) lin[need - 1 - i] = at (i);
        const int end = need;                             // indice apres le dernier echantillon

        float best = 0.0f;
        for (int tau = 0; tau <= tauMax + 1; ++tau) nsdf[tau] = 0.0f;
        // apres une nouvelle attaque, seule la partie qui suit l'attaque est analysee : l'ancienne corde ne trompe plus l'analyse
        int top = tauMax;
        lastTop = 0;
        const int avail = (note >= 0 && sinceOnsetDec < (int) (0.5 * fsd)) ? sinceOnsetDec + 16 : (1 << 24);
        for (int tau = 1; tau <= tauMax + 1; ++tau)
        {
            if (std::max (wMin, (int) (tau * window)) + tau > avail) { top = std::min (tauMax, tau - 2); break; }
            nsdf[tau] = nsdfAt (tau, end, wMin);
        }
        lastTop = top;
        if (top < tauMin + 2) return false;

        // maxima cles : un maximum par lobe positif, apres le premier passage sous zero
        int nKeys = 0;
        int t = 1;
        while (t <= top && nsdf[t] > 0.0f) ++t;
        while (t <= top)
        {
            while (t <= top && nsdf[t] <= 0.0f) ++t;
            int bi = -1; float bv = 0.0f;
            while (t <= top && nsdf[t] > 0.0f) { if (nsdf[t] > bv) { bv = nsdf[t]; bi = t; } ++t; }
            if (bi >= tauMin && (t <= top || top == tauMax) && nKeys < maxKeys) { keyIdx[nKeys++] = bi; best = std::max (best, bv); }
        }
        if (nKeys == 0 || best < 0.3f) return false;

        const float k = 0.96f;
        int sel = keyIdx[0];
        for (int i = 0; i < nKeys; ++i) if (nsdf[keyIdx[i]] >= k * best) { sel = keyIdx[i]; break; }

        // correction d'octave (fondamentale faible des cordes graves) : seulement si la periode choisie est peu nette et si
        // la periode double (ou triple) est nettement meilleure ; sinon une corde plus aigue etait prise pour une plus grave
        if (nsdf[sel] < 0.90f)
        for (int mult = 2; mult <= 3; ++mult)
        {
            const int cand = sel * mult;
            if (cand + 3 > top) break;
            int ci = cand; float cv = nsdf[cand];
            for (int d = -3; d <= 3; ++d)
                if (cand + d >= tauMin && cand + d <= tauMax && nsdf[cand + d] > cv) { cv = nsdf[cand + d]; ci = cand + d; }
            if (cv > 0.85f && cv > nsdf[sel] + 0.10f) { sel = ci; break; }
        }

        // interpolation parabolique
        float tauF = (float) sel;
        const float a = nsdf[sel - 1], b = nsdf[sel], c = nsdf[sel + 1];
        const float den = a - 2.0f * b + c;
        if (std::abs (den) > 1.0e-9f) tauF += 0.5f * (a - c) / den;
        f0 = (float) (fsd / tauF);
        lastTau = tauF;
        clar = b;
        isChord = false;
        {
            // power chord (fondamentale + quinte, avec ou sans octave)
            const float half = tauF * 0.5f; const float low = (float) (fsd / (s.lowestHz * 0.97f));
            auto semis = [this] (float T) { return (int) std::lround (pitchOf (T)); };
            float bestR = 1.0f, bestT = 0.0f;
            if (heldChord && note >= 0)                              // l'accord en cours est-il rejoue ?
            {
                const int d = semis (tauF) - note;
                if (d == 7 || d == 12 || d == 19 || d == 24 || d == -12 || d == 0)
                {
                    const float r = chordResidue (notePeriod, avail);
                    if (r > 1.5f) { if (onsetFlag) { clar = 0.0f; return false; } }
                    else if (r < 0.20f) { bestR = r; bestT = notePeriod; }
                }
            }
            if (bestT == 0.0f && half >= tauMin) { const float r = chordResidue (half, avail); if (r < 0.05f) { bestR = r; bestT = half; } }
            if (bestT == 0.0f && clar < 0.93f)
            {
                float t0 = low * 0.985f; const float step = 0.971532f;   // quart de ton
                for (int i = 0; i < 54 && t0 > tauMin; ++i, t0 *= step) { const float r = chordResidue (t0, avail); if (r < bestR) { bestR = r; bestT = t0; } }
                if (! (bestR < 0.13f && bestR < 0.35f * (1.0f - clar))) bestT = 0.0f;
            }
            if (bestT > 0.0f)
            {
                bestT = refineChord (bestT, avail);
                const int root = semis (bestT);
                // la fondamentale sonnait deja (note seule) et seule la quinte vient d'etre jouee : c'est la quinte
                if (onsetFlag && note == root && ! heldChord && rootContinues (bestT)) ringRoot = root;
                if (root == ringRoot) { f0 = (float) (fsd / (bestT * 2.0f / 3.0f)); lastTau = bestT * 2.0f / 3.0f; }
                else { isChord = true; f0 = (float) (fsd / bestT); lastTau = bestT; }
                clar = std::max (clar, 1.0f - bestR);
            }
        }
        return f0 >= s.lowestHz * 0.97f && f0 <= 1500.0f;
    }

    float nsdfAt (int tau, int end, int wMin) const
    {
        const int w = std::max (wMin, (int) (tau * window));
        const int i0 = end - w;
        if (i0 - tau < 0) return 0.0f;
        double r = 0.0, m = 0.0;
        const float* p = lin + i0;
        const float* q = lin + i0 - tau;
        for (int i = 0; i < w; ++i) { r += (double) p[i] * q[i]; m += (double) p[i] * p[i] + (double) q[i] * q[i]; }
        return m > 1.0e-12 ? (float) (2.0 * r / m) : 0.0f;
    }

    // ------------------------------------------------------------------ power chords
    // energie restante apres deux peignes (periodes de la fondamentale et de la quinte), rapportee a l'attendu sans correlation
    float chordResidue (float T, int avail) const
    {
        const float q = T * 2.0f / 3.0f; const int w = std::max ((int) (0.010 * fsd), (int) (0.6f * T));
        if (w + (int) (T + q) + 3 > avail) return 2.0f;
        double e = 0, m = 0;
        for (int i = 0; i < w; ++i)
        {
            const float a = at (i), b = at (i + T), c = at (i + q), d = at (i + T + q); const float y = a - b - c + d;
            e += y * y; m += a * a + b * b + c * c + d * d;
        }
        return m > 1e-12 ? (float) (e / m) : 1.0f;
    }

    // hauteur fine de la fondamentale d'un accord : creux du residu a deux peignes autour de T
    float refineChord (float T, int avail) const
    {
        float v[9]; int b = 0;
        for (int j = 0; j < 9; ++j) { v[j] = chordResidue (T * (1.0f + 0.006f * (j - 4)), avail); if (v[j] < v[b]) b = j; }
        if (b == 0 || b == 8) return T;
        const float d = v[b - 1] - 2.0f * v[b] + v[b + 1];
        return T * (1.0f + 0.006f * ((float) (b - 4) + (d > 1e-9f ? std::clamp (0.5f * (v[b - 1] - v[b + 1]) / d, -1.0f, 1.0f) : 0.0f)));
    }

    // quinte ecartee par un peigne : la fondamentale continue-t-elle sans rupture a travers l'attaque ?
    bool rootContinues (float T) const
    {
        const float q = T * 2.0f / 3.0f; const int L = (int) (0.5f * T), b0 = sinceOnsetDec - 1 - (int) q - 8;
        if (b0 - L < 0) return false;
        double r = 0, m = 0;
        for (int i = 0; i < L; ++i)
        {
            const float a = at (b0 - i) - at (b0 - i + q), b = at (b0 - i + 2 * T) - at (b0 - i + 2 * T + q);
            r += a * b; m += a * a + b * b;
        }
        return m > 1e-12 && 2 * r / m > 0.80;
    }

    // ------------------------------------------------------------------ mesures autour d'une attaque
    // la corde a-t-elle vraiment ete rejouee ? coh : ressemblance entre ce qui suit l'attaque et la periode d'avant (proche de 1 si
    // la vibration continue : bruit de frette, glisse) ; ratio : energie apres / avant (faible si la corde vient d'etre etouffee)
    void continuity (float& coh, float& ratio) const
    {
        const int S = std::min (sinceOnsetDec, 2000); const float T = lastTau; const int L = std::min ((int) T, S);
        coh = 0;
        for (int k = 1; k <= 3; ++k)
            for (int j = -3; j <= 3; ++j)
            {
                const float D = T * k * (1.0f + 0.008f * j); if (S - 1 - L + D < S - 8) continue;      // seulement ce qui precede l'attaque
                double r = 0, m = 0;
                for (int i = 0; i < L; ++i) { const float a = at (S - 1 - i), b = at (S - 1 - i + D); r += a * b; m += a * a + b * b; }
                coh = std::max (coh, m > 1e-12 ? (float) (2 * r / m) : 0.0f);
            }
        double e1 = 0, e0 = 0; const int P = (int) T;
        for (int i = 0; i < P; ++i) { e1 += at (i) * at (i); e0 += at (S + i) * at (S + i); }
        ratio = (float) ((e1 + 1e-12) / (e0 + 1e-12));
    }

    // part d'energie qui reste apres un peigne de periode tau sur une fenetre de w echantillons (derniers echantillons)
    float oddResidue (float tau, int w) const
    {
        if (tau < 2.0f) return 0.0f;
        const int need = w + (int) tau + 4;
        double ex = 0.0, ey = 0.0;
        for (int i = 0; i < w; ++i)
        {
            const float xn = at (i);
            const float pos = (float) i + tau; const int ip = (int) pos; const float fr = pos - (float) ip;
            if (ip + 1 >= need) break;
            const float xd = at (ip) + fr * (at (ip + 1) - at (ip));
            ex += (double) xn * xn; ey += (double) (xn - xd) * (xn - xd);
        }
        return ex > 1e-12 ? (float) (ey / (4.0 * ex)) : 0.0f;
    }

    // residu apres un peigne de periode T (la meilleure a 1,5 % pres), sur 0,8 fois la periode P ; 2 = pas encore assez de signal
    float combResidue (float T, float P, float seen) const
    {
        const int w = std::max (8, (int) (0.8f * P)); if ((float) w + T * 1.015f + 3.0f > seen) return 2.0f;
        float best = 1.0f;
        for (int j = -3; j <= 3; ++j)
        {
            const float D = T * (1.0f + 0.005f * (float) j); const int ip = (int) D; const float fr = D - (float) ip; double e = 0, m = 0;
            for (int i = 0; i < w; ++i) { const float a = at (i), b0 = at (i + ip), b1 = at (i + ip + 1), b = b0 + fr * (b1 - b0); e += (a - b) * (a - b); m += a * a + b * b; }
            if (m > 1e-12) best = std::min (best, (float) (0.5 * e / m));
        }
        return best;
    }

    // energie moyenne sur la fenetre qui a donne la hauteur
    float energyAt (float tau) const
    {
        const int w = std::max ((int) (0.012 * fsd), (int) (tau * 0.8f)) + (int) tau; double e = 0.0;
        for (int i = 0; i < w; ++i) e += (double) at (i) * at (i);
        return (float) (e / w);
    }

    // ------------------------------------------------------------------ MIDI
    void startNote (int c, float pitch, bool fromPick, int sample, const Settings& s, Event* ev, int& nEv)
    {
        if (trace != nullptr) trace->starts.push_back ({ clock, clock - (fromPick ? (long long) sinceOnsetDec * decim : 0), c, pitch, fromPick });
        glide.learn();
        for (int h = 7; h > 0; --h) recentNotes[h] = recentNotes[h - 1];
        recentNotes[0] = lastRaw;
        note = c; heldChord = isChord; detectedMidi = pitch;
        notePeriod = (float) (fsd / (440.0 * std::pow (2.0, (c - 69) / 12.0)));     // periode de la note juste
        const int out = std::clamp (c + effectiveTranspose (s), 0, 127);
        // velocite : crete des 30 premieres ms au-dessus du seuil (36 dB de dynamique)
        const float pk = std::max (onsetPeak, envDb);
        float v = std::clamp ((pk - s.sensDb) / 36.0f, 0.0f, 1.0f);
        v = std::sqrt (v);
        const float vel = 100.0f + (1.0f + 126.0f * v - 100.0f) * std::clamp (s.dyn, 0.0f, 1.0f);
        lastVelocity = std::clamp ((int) std::lround (vel), 1, 127);
        bendP = s.bendRange > 0 ? pitch - (float) c : 0.0f; bendV = bendLead = 0.0f; bendJump = bendOver = 0; noteStart = bendClock = clock;
        if (s.bendRange > 0) sendBend (settled (bendP), sample, s, ev, nEv, true);
        else if (lastBend != 8192) { push (ev, nEv, { Event::Bend, sample, s.channel, 8192 }); lastBend = 8192; }
        push (ev, nEv, { Event::NoteOn, sample, s.channel, out * 128 + lastVelocity });
        sentNote = out; sentChannel = s.channel;
        candCount = 0; candNote = c;
    }

    void stopNote (int sample, const Settings&, Event* ev, int& nEv)
    {
        if (sentNote >= 0) push (ev, nEv, { Event::NoteOff, sample, sentChannel, sentNote });
        sentNote = -1;
    }

    void sendBend (float semis, int sample, const Settings& s, Event* ev, int& nEv, bool force = false)
    {
        const int v = std::clamp (8192 + (int) std::lround (semis / (float) s.bendRange * 8191.0f), 0, 16383);
        if (force || std::abs (v - lastBend) >= 8) { push (ev, nEv, { Event::Bend, sample, s.channel, v }); lastBend = v; }
    }

    // ------------------------------------------------------------------ etat
    static constexpr int maxLag = 1400, maxKeys = 64, histMax = 16;
    static constexpr int recent = 18;                                // x 2,5 ms = 45 ms
    static constexpr float window = 0.8f;                            // fenetre d'analyse : 0,8 periode, au moins 12 ms

    double fs = 48000.0, fsd = 8000.0;
    int decim = 6, decCount = 0, hopCount = 0, writePos = 0;
    Biquad hp, lp[3], hfHp;
    float ring[ringSize] {}, lin[ringSize] {}, nsdf[maxLag + 4] {};
    int keyIdx[maxKeys] {};

    // niveau et attaques
    PickDetector picks;
    float env = 0.0f, envHist[32] {}, fastE = 0.0f, hfE = 0, hfBlock = 0, hfPrev = 0, hfHist[recent + 2] {}, enHist[recent + 2] {}, enPrev = 0, enBlock = 0, enSince = 0;
    int envPos = 0, hfCount = 0, gateLowTime = 0, onsetAge = 1 << 20, sinceOnsetDec = 1 << 24;
    bool onsetFlag = false, deferred = false;                        // deferred : octave au-dessus de la note en cours, laissee a analyse()
    float onsetPeak = -120.0f, energyBefore = 0;

    // decision rapide et montee d'attaque
    Early earlyScan; AttackGlide glide;
    float recentNotes[8] {}, lastPeriods[4] {}, prevPeriod = 0, lastRaw = 0;

    // note en cours
    float hist[histMax] {}, notePeriod = 0.0f, lastTau = 0.0f;
    int histCount = 0, candNote = -1, candCount = 0, note = -1, sentChannel = 1, rpnSentFor = -1, lastTop = 0, ringRoot = -1;
    bool isChord = false, heldChord = false;

    // pitch bend
    float bendP = 0.0f, bendV = 0.0f, bendLead = 0.0f, jumpZ = 0.0f; int bendJump = 0, bendOver = 0;
    long long clock = 0, noteStart = 0, bendClock = 0;
};
} // namespace omi
