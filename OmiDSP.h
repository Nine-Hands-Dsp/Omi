#pragma once

#include <cmath>
#include <cstring>
#include <algorithm>
#include <array>
#include <iterator>

//==============================================================================
// OMI (NINE HANDS | DSP) - convertisseur guitare -> MIDI monophonique, dans l'esprit des interfaces GK-MIDI Roland (GI-20).
//
// Detection de hauteur renforcee pour les accordages tres graves (7 / 8 cordes, jusqu'a ~25 Hz) :
//  1. pre-traitement : passe-haut 18 Hz, passe-bas 6e ordre a 1,4 kHz (retire les harmoniques aigues qui trompent
//     l'analyse), decimation vers ~8-9 kHz ;
//  2. methode McLeod (NSDF) avec une fenetre propre a chaque decalage (0,8 periode, au moins 12 ms) : une note aigue
//     est detectee en quelques ms, une note grave dispose de la fenetre dont elle a besoin ; apres une nouvelle attaque
//     (passage d'une corde a l'autre), seule la partie qui suit l'attaque est analysee ;
//  3. correction d'octave prudente : sur les cordes graves, la fondamentale captee par le micro est faible et
//     l'harmonique 2 domine ; une periode double (ou triple) n'est preferee que si la periode trouvee est peu nette et la
//     periode double nettement meilleure, jamais sous la note la plus grave reglee (Lowest note) ;
//  4. stabilisation : mediane glissante des estimations, confirmation sur plusieurs analyses avant une nouvelle note,
//     saut d'octave exige deux fois plus de confirmations, hysteresis de 0,6 demi-ton entre deux notes ;
//  5. tenue : une analyse ratee (fin de note, bruit) ne coupe jamais la note ; seule la porte de niveau (seuil SENS
//     avec 6 dB d'hysteresis) ou une nouvelle note confirmee y mettent fin ;
//  6. rythmiques rapides : chaque coup de mediator est cherche par l'energie, les aigus et 7 bandes a la fois (toutes les 45 ms au
//     plus) ; sur la meme note, il faut que la vibration grave soit rompue par le coup, sinon c'est un bruit de main ;
//  7. power chords : deux peignes (fondamentale et quinte) reconnaissent l'accord et donnent sa fondamentale.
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

struct Settings
{
    float sensDb = -48.0f;    // seuil de detection (niveau crete d'entree, dBFS)
    float dyn = 0.7f;         // 0 = velocite fixe (100), 1 = toute la dynamique du jeu
    int   bendRange = 0;      // 0 = chromatique (pas de pitch bend), sinon plage en demi-tons
    int   transpose = 0;      // demi-tons
    int   feel = 1;           // 0 rapide, 1 normal, 2 stable (comme le PLAY FEEL du GI-20)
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

class Tracker
{
public:
    static constexpr int ringSize = 8192;          // ~0,9 s a 9 kHz
    static constexpr int hop = 32;                 // une analyse toutes les ~3,6 ms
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
        picks.reset(); hfHp.reset(); hfE = hfBlock = hfPrev = enPrev = enBlock = 0.0f; hfCount = 0;
        std::fill (std::begin (hfHist), std::end (hfHist), 0.0f);
        std::fill (std::begin (enHist), std::end (enHist), 0.0f);
        std::fill (std::begin (envHist), std::end (envHist), -120.0f);
        isChord = heldChord = false; ringRoot = -1; sinceOnsetDec = 1 << 24;
        hp.reset(); for (auto& f : lp) f.reset();
        std::memset (ring, 0, sizeof (ring));
        writePos = 0; decCount = 0; hopCount = 0;
        env = 0.0f; fastE = 0.0f; envDb = -120.0f; gateOpen = false; gateLowTime = 0;
        onsetFlag = false; onsetPeak = -120.0f; onsetAge = 1 << 20;
        histCount = 0; candNote = -1; candCount = 0;
        note = -1; sentNote = -1; lastBend = 8192; bendSm = 0.0f;
        detectedMidi = -1.0f; clarity = 0.0f; rpnSentFor = -1;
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
            const float in = x[i];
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
            if ((energyOnset || brightOnset || bandsOnset) && env > 1.0e-3f && onsetAge > (int) (0.045 * fs))
            {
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
                if (++hopCount >= hop)
                {
                    hopCount = 0;
                    analyse (i, s, ev, nEv);
                }
            }
        }
    }

    // informations pour l'ecran (lues par l'interface)
    float detectedMidi = -1.0f, clarity = 0.0f, envDb = -120.0f;
    int sentNote = -1, lastVelocity = 0, lastBend = 8192;
    bool gateOpen = false;

private:
    static float toDb (float a) { return a > 1.0e-6f ? 20.0f * std::log10 (a) : -120.0f; }
    static void push (Event* ev, int& nEv, Event e) { if (nEv < maxEvents) ev[nEv++] = e; }
    inline float at (int back) const { return ring[(writePos - 1 - back) & (ringSize - 1)]; }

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
            note = -1; candNote = -1; candCount = 0; histCount = 0; detectedMidi = -1.0f; clarity = 0.0f;
            onsetFlag = false;
            return;
        }

        float f0 = 0.0f, clar = 0.0f;
        bool ok = detect (s, f0, clar);
        clarity = clar;
        // jamais de coup perdu : si la hauteur reste floue ~55 ms apres l'attaque (rythmique etouffee), la meilleure estimation, sinon
        // la note precedente, est envoyee
        if (onsetFlag && note >= 0 && sinceOnsetDec > (int) (std::max (0.055, 2.1 / (double) s.lowestHz) * fsd) && (! ok || clar < 0.7f))
        {
            const int c = (ok && clar >= 0.5f) ? (int) std::lround (69.0f + 12.0f * std::log2 (f0 / 440.0f)) : note;
            onsetFlag = false; histCount = 0;
            if (sentNote >= 0) stopNote (sample, s, ev, nEv);
            startNote (c, (float) c, sample, s, ev, nEv);
            return;
        }
        if (onsetFlag && note >= 0 && notePeriod + 2 > lastTop) return;   // la meme note est peut-etre rejouee : attendre de voir sa periode
        const float minClarity = s.feel == 0 ? 0.65f : (s.feel == 1 ? 0.62f : 0.70f);
        if (! ok || clar < minClarity) return;                    // analyse ratee : la note en cours est tenue

        const float midi = 69.0f + 12.0f * std::log2 (f0 / 440.0f);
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

        int confirmBase = s.feel == 0 ? 2 : (s.feel == 1 ? 3 : 5);
        if (clar >= 0.87f) confirmBase = std::max (1, confirmBase - 1);
        int c = (int) std::lround (med);

        // tenue d'octave : la note en cours sonne encore et l'on joue la meme note une ou deux octaves au-dessus ->
        // la premiere note est gardee (le melange des deux cordes reste periodique a la periode de la premiere)
        if (s.octaveHold && note >= 0 && (c == note + 12 || c == note + 24) && notePeriod > 0.0f)
        {
            const int pc = (int) std::lround (notePeriod);
            if (pc + 2 > lastTop) return;                         // periode de la premiere note pas encore visible : attendre
            float v = 0.0f;
            for (int d = -2; d <= 2; ++d) v = std::max (v, nsdf[pc + d]);
            // la premiere note sonne-t-elle encore ? le peigne a la periode de la nouvelle note efface celle-ci (et les
            // harmoniques paires de la premiere) : il reste les harmoniques impaires de la premiere si elle sonne encore
            const float odd = oddResidue (lastTau, pc);
            if (v >= 0.80f && onsetFlag && odd >= 0.07f) c = note;     // la corde grave vient d'etre rejouee (ses harmoniques impaires dominent)
            else if (v >= 0.80f && odd >= 0.014f && onsetFlag && sinceOnsetDec < (int) (0.062 * fsd)) return;   // sonne-t-elle vraiment encore ? (corde peut-etre en train d'etre etouffee)
            else if (v >= 0.80f && odd >= 0.014f) { onsetFlag = false; candNote = note; candCount = 0; detectedMidi = (float) note; return; }
        }

        if (note < 0 || onsetFlag)
        {
            // nouvelle note : confirmation sur plusieurs analyses
            if (c == candNote) ++candCount; else { candNote = c; candCount = 1; }
            if (candCount >= confirmBase)
            {
                if (onsetFlag && note >= 0)
                {
                    float coh, ratio; continuity (coh, ratio);
                    // corde etouffee (l'energie s'effondre), ou meme note dont la vibration continue sans rupture (bruit de frette,
                    // glisse) : ce n'est pas un coup de mediator
                    const bool notPicked = c != note ? ratio < 0.10f
                                                     : ratio < 0.4f || (heldChord ? coh > 0.92f && ratio < 1.2f : coh > 0.96f && ratio < 1.05f);
                    if (notPicked) { onsetFlag = false; candNote = note; candCount = 0; return; }
                }
                if (onsetFlag && note >= 0 && ! heldChord && c == note + 7) ringRoot = note;   // quinte jouee sur une fondamentale qui sonne encore
                const bool retrig = onsetFlag;
                onsetFlag = false;
                if (sentNote >= 0 && (retrig || c != note)) stopNote (sample, s, ev, nEv);
                startNote (c, med, sample, s, ev, nEv);
            }
            return;
        }

        // une note est en cours
        const float dev = med - (float) note;
        if (s.bendRange > 0 && std::abs (dev) <= (float) s.bendRange - 0.5f)
        {
            // mode BEND : le glissement suit en pitch bend (lisse)
            bendSm += (dev - bendSm) * 0.5f;
            sendBend (bendSm, sample, s, ev, nEv);
            candNote = note; candCount = 0;
            return;
        }
        if (std::abs (med - (float) note) < 0.6f) { candNote = note; candCount = 0; return; }   // hysteresis

        // changement de note sans attaque (legato, hammer-on, slide en mode chromatique) : la nouvelle hauteur doit tenir ~32 ms
        // fin de note (la corde s'eteint) : ce qui reste (autres cordes, bruit de main) ne fait pas changer de note
        if (envDb < envHist[(envPos + 32 - 20) & 31] - 8.0f || clar < 0.88f) { candNote = note; candCount = 0; return; }
        const int interval = std::abs (c - note);
        const bool octaveJump = interval == 12 || interval == 24 || interval == 19;
        const int legBase = s.feel == 0 ? 5 : (s.feel == 1 ? 8 : 12);
        const int need = octaveJump ? legBase * 2 : (interval == 1 ? legBase + 4 : legBase);
        if (c == candNote) ++candCount; else { candNote = c; candCount = 1; }
        if (candCount >= need)
        {
            stopNote (sample, s, ev, nEv);
            startNote (c, med, sample, s, ev, nEv);
        }
    }

    // ------------------------------------------------------------------ hauteur : NSDF a fenetre par decalage + correction d'octave
    bool detect (const Settings& s, float& f0, float& clar)
    {
        const int tauMin = std::max (2, (int) std::floor (fsd / 1400.0));
        const int tauMax = std::min (maxLag - 2, (int) std::ceil (fsd / std::max (20.0f, s.lowestHz * 0.97f)));
        const int wMin = (int) (12 * 0.001 * fsd);
        // copie lineaire des derniers echantillons (le plus recent en dernier)
        const int need = std::min (ringSize - 1, (int) (tauMax * 0.8f) + tauMax + 8 + wMin);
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
            if (std::max (wMin, (int) (tau * 0.8f)) + tau > avail) { top = std::min (tauMax, tau - 2); break; }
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
            auto semis = [this] (float T) { return (int) std::lround (69.0f + 12.0f * std::log2 ((float) fsd / T / 440.0f)); };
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

    // energie restante apres deux peignes (periodes de la fondamentale et de la quinte), rapportee a l'attendu sans correlation
    float chordResidue (float T, int avail) const
    {
        const float q = T * 2.0f / 3.0f; const int w = std::max ((int) (0.010 * fsd), (int) (0.6f * T));
        if (w + (int) (T + q) + 3 > avail) return 2.0f;
        auto rd = [this] (float p) { const int i = (int) p; const float f = p - (float) i; const float a = at (i); return a + f * (at (i + 1) - a); };
        double e = 0, m = 0;
        for (int i = 0; i < w; ++i)
        {
            const float a = at (i), b = rd (i + T), c = rd (i + q), d = rd (i + T + q); const float y = a - b - c + d;
            e += y * y; m += a * a + b * b + c * c + d * d;
        }
        return m > 1e-12 ? (float) (e / m) : 1.0f;
    }

    // quinte ecartee par un peigne : la fondamentale continue-t-elle sans rupture a travers l'attaque ?
    bool rootContinues (float T) const
    {
        const float q = T * 2.0f / 3.0f; const int L = (int) (0.5f * T), b0 = sinceOnsetDec - 1 - (int) q - 8;
        if (b0 - L < 0) return false;
        auto rd = [this] (float p) { const int i = (int) p; const float f = p - (float) i; const float a = at (i); return a + f * (at (i + 1) - a); };
        double r = 0, m = 0;
        for (int i = 0; i < L; ++i)
        {
            const float a = at (b0 - i) - rd (b0 - i + q), b = rd (b0 - i + 2 * T) - rd (b0 - i + 2 * T + q);
            r += a * b; m += a * a + b * b;
        }
        return m > 1e-12 && 2 * r / m > 0.80;
    }

    // la corde a-t-elle vraiment ete rejouee ? coh : ressemblance entre ce qui suit l'attaque et la periode d'avant (proche de 1 si
    // la vibration continue : bruit de frette, glisse) ; ratio : energie apres / avant (faible si la corde vient d'etre etouffee)
    void continuity (float& coh, float& ratio) const
    {
        const int S = std::min (sinceOnsetDec, 2000); const float T = lastTau; const int L = std::min ((int) T, S);
        auto rd = [this] (float p) { const int i = (int) p; const float f = p - (float) i; const float a = at (i); return a + f * (at (i + 1) - a); };
        coh = 0;
        for (int k = 1; k <= 2; ++k)
        {
            double r = 0, m = 0;
            for (int i = 0; i < L; ++i) { const float a = at (S - 1 - i), b = rd (S - 1 - i + T * k); r += a * b; m += a * a + b * b; }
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

    float nsdfAt (int tau, int end, int wMin) const
    {
        const int w = std::max (wMin, (int) (tau * 0.8f));         // 0,8 periode (au moins 12 ms)
        const int i0 = end - w;
        if (i0 - tau < 0) return 0.0f;
        double r = 0.0, m = 0.0;
        const float* p = lin + i0;
        const float* q = lin + i0 - tau;
        for (int i = 0; i < w; ++i) { r += (double) p[i] * q[i]; m += (double) p[i] * p[i] + (double) q[i] * q[i]; }
        return m > 1.0e-12 ? (float) (2.0 * r / m) : 0.0f;
    }

    // ------------------------------------------------------------------ MIDI
public:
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
private:
    void startNote (int c, float med, int sample, const Settings& s, Event* ev, int& nEv)
    {
        note = c; heldChord = isChord; detectedMidi = med;
        notePeriod = (float) (fsd / (440.0 * std::pow (2.0, (c - 69) / 12.0)));     // periode de la note juste
        const int out = std::clamp (c + effectiveTranspose (s), 0, 127);
        // velocite : crete des 30 premieres ms au-dessus du seuil (36 dB de dynamique)
        const float pk = std::max (onsetPeak, envDb);
        float v = std::clamp ((pk - s.sensDb) / 36.0f, 0.0f, 1.0f);
        v = std::sqrt (v);
        const float vel = 100.0f + (1.0f + 126.0f * v - 100.0f) * std::clamp (s.dyn, 0.0f, 1.0f);
        lastVelocity = std::clamp ((int) std::lround (vel), 1, 127);
        bendSm = s.bendRange > 0 ? (med - (float) c) : 0.0f;
        if (s.bendRange > 0) sendBend (bendSm, sample, s, ev, nEv, true);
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

    double fs = 48000.0, fsd = 8000.0;
    PickDetector picks;
    float envHist[32] {}; int envPos = 0;
    bool isChord = false, heldChord = false; int ringRoot = -1;
    static constexpr int recent = 18;                                // x 2,5 ms = 45 ms
    Biquad hfHp; float hfE = 0, hfBlock = 0, hfPrev = 0, hfHist[recent + 2] {}, enHist[recent + 2] {}, enPrev = 0, enBlock = 0; int hfCount = 0;
    int decim = 6, decCount = 0, hopCount = 0, writePos = 0;
    Biquad hp, lp[3];
    float ring[ringSize] {};
    static constexpr int maxLag = 1400;
    float lin[ringSize] {};
    float nsdf[maxLag + 4] {};
    int sinceOnsetDec = 1 << 24;
    static constexpr int maxKeys = 64;
    int keyIdx[maxKeys] {};

    float fastE = 0.0f;
    float env = 0.0f, onsetPeak = -120.0f;
    int gateLowTime = 0, onsetAge = 1 << 20;
    bool onsetFlag = false;
    static constexpr int histMax = 16;
    float hist[histMax] {};
    int histCount = 0, candNote = -1, candCount = 0;
    int note = -1, sentChannel = 1, rpnSentFor = -1, lastTop = 0;
    float notePeriod = 0.0f, lastTau = 0.0f;
    float bendSm = 0.0f;
};
} // namespace omi
