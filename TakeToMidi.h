#pragma once
#include <juce_core/juce_core.h>
#include <atomic>
#include <functional>
#include <memory>
#include "OmiDSP.h"

//==============================================================================
// OMI (NINE HANDS | DSP) - enregistrement dans la piste MIDI de REAPER.
// A la fin de chaque enregistrement sur la piste d'Omi, la prise audio est relue, convertie en notes (OmiTranscribe.h) et posee
// en clip MIDI dans la piste qui recoit deja le MIDI d'Omi : memes bornes que le clip audio, donc toujours cale dessus.
//  - en lecture, la ou il y a un clip MIDI, lui seul est joue : le MIDI en direct se tait (jamais de notes doublees) ;
//  - nouvelle prise au meme endroit : le clip d'Omi est remplace ; s'il a ete retouche, il est garde, muet ;
//  - pendant l'enregistrement, les clips MIDI deja la sont muets : on entend seulement ce qu'on joue ;
//  - les clips audio deja enregistres se convertissent aussi (selection, ou toute la piste).
// Tout passe par le thread de messages (tick, ~60 Hz), sauf la conversion (son propre thread) et les deux fonctions du thread audio.
//==============================================================================
namespace omi
{
class ReaperBridge;

class TakeToMidi
{
public:
    explicit TakeToMidi (ReaperBridge&);
    ~TakeToMidi();

    std::function<Settings()> settings;            // reglages d'Omi, lus au debut de chaque conversion

    // reglages enregistres avec le projet
    bool recordItems = true;                       // un clip MIDI a la fin de chaque enregistrement
    std::atomic<bool> itemsFirst { true };         // en lecture, la ou il y a un clip MIDI, lui seul est joue

    void tick();                                   // thread de messages, ~60 Hz
    bool available() const;                        // dans REAPER, avec toutes les fonctions utiles

    // clips audio deja enregistres
    int  audioItems (bool wholeTrack) const;       // nombre de clips audio selectionnes (projet), ou de toute la piste d'Omi
    int  convert (bool wholeTrack);
    void cancel();

    // etat, pour la fenetre (thread de messages)
    bool recording() const;                        // enregistrement en cours sur la piste d'Omi, un clip MIDI suivra
    int  percent() const;                          // conversion en cours : 0 a 100, sinon -1
    juce::String takeMessage();                    // resultat a afficher, une seule fois (vide sinon)

    // thread audio
    bool itemPlays (double seconds) const noexcept;        // position de lecture (transport en marche) sur un clip MIDI
    void heard (bool on, bool timeKnown, double seconds) noexcept;     // Omi ON ou OFF (footswitch) pendant l'enregistrement
    bool hushOnce() noexcept { return hush.exchange (false, std::memory_order_relaxed); }     // clip rendu muet au milieu d'une note : la couper

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    std::atomic<bool> hush { false };
    std::atomic<bool> recordingHere { false };     // enregistrement en cours sur la piste d'Omi (ou sur une piste qui lui envoie son son)

    // positions couvertes par des clips MIDI : ecrites par le thread de messages, lues sans verrou par le thread audio
    struct Cover
    {
        static constexpr int most = 512;
        std::atomic<unsigned> stamp { 0 };         // impair pendant l'ecriture
        std::atomic<int> count { 0 };
        std::atomic<double> from[most] {}, to[most] {}, shift { 0.0 };        // shift : temps du plugin - temps du projet
    } cover;
    mutable std::atomic<double> hostSeconds { -1.0e9 };
    mutable std::atomic<bool> lastPlays { false };

    // Omi ON / OFF pendant l'enregistrement : ecrit par le thread audio, lu apres l'arret
    struct Switches
    {
        static constexpr int most = 256;
        std::atomic<int> pass { 0 }, count { 0 };
        struct At { double seconds; bool on; } at[most] {};
        int writing = -1; bool last = false;       // thread audio
        std::atomic<bool> timed { true };
    } switches;

    JUCE_DECLARE_NON_COPYABLE (TakeToMidi)
};
} // namespace omi
