// Omi dans un REAPER imite (reaper_mock.h) : enregistrement -> clip MIDI, reprises, lecture sans notes doublees, clips deja enregistres.
// Usage : OmiReaperTest [prise.f32 (mono, 48 kHz)]
#include <set>
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "reaper_mock.h"
#include "OmiTranscribe.h"
using namespace juce;
using mock::P;

static int passed = 0, total = 0;
static bool check (const String& what, bool good) { ++total; if (good) ++passed; std::printf ("  %-86s %s\n", what.toRawUTF8(), good ? "ok" : "ERREUR"); return good; }

// corde de guitare : harmoniques legerement faux, attaque de mediator, notes { debut, hauteur, duree }
struct Hit { double at; int pitch; double len; };
static std::vector<float> guitar (const std::vector<Hit>& hits, double seconds, int rate = 48000)
{
    std::vector<float> x ((size_t) (seconds * rate)); Random rnd (7);
    for (const auto& h : hits)
    {
        const double f = 440.0 * std::pow (2.0, (h.pitch - 69) / 12.0); const auto a = (size_t) (h.at * rate), n = (size_t) (h.len * rate);
        for (size_t i = 0; i < n && a + i < x.size(); ++i)
        {
            const double t = (double) i / rate, end = jmin (1.0, (double) (n - i) / (0.012 * rate)); double v = 0;
            for (int k = 1; k <= 14; ++k) { const double fk = f * k * std::sqrt (1 + 0.0002 * k * k); if (fk > 6000) break; v += (k == 1 ? 0.3 : 1.0 / k) * std::exp (-t * (0.8 + 0.5 * k)) * std::sin (MathConstants<double>::twoPi * fk * t + k * 0.7); }
            v += 0.8 * std::exp (-t / 0.002) * (rnd.nextDouble() - 0.5);
            x[a + i] += (float) (0.35 * v * jmin (1.0, t / 0.0008) * end);
        }
    }
    return x;
}

struct Head : AudioPlayHead
{
    bool playing = false, recording = false, timed = true; double at = 0;
    Optional<PositionInfo> getPosition() const override { PositionInfo i; i.setIsPlaying (playing); i.setIsRecording (recording); if (timed) i.setTimeInSeconds (at); return i; }
};

static bool itemFromStart = false;         // le clip audio existe des le debut de l'enregistrement et s'allonge, ou n'arrive qu'a l'arret : Omi doit marcher dans les deux cas
struct Rig
{
    mock::Item* growing = nullptr;
    mock::Project project; mock::Host host; Head head; std::unique_ptr<OmiAudioProcessor> omi; mock::Track* gtr = nullptr; mock::Track* bass = nullptr; int files = 0;
    std::vector<std::pair<double, MidiMessage>> live;           // MIDI en direct : position de lecture, message
    explicit Rig (bool midiTrack = true, std::set<std::string> missing = {})
    {
        P = &project; project.missing = std::move (missing);
        gtr = project.addTrack ("GTR"); gtr->v["I_RECARM"] = 1; project.omi = gtr;
        auto* reverb = project.addTrack ("REVERB"); project.addSend (gtr, reverb, 0, 0);                 // bus de son : n'est pas une piste MIDI
        if (midiTrack) { bass = project.addTrack ("Omi - Bass"); bass->fx.push_back ("VST3i: Bass (Someone)"); bass->instrument = 0; project.addSend (gtr, bass, -1, 0); }
        load();
    }
    ~Rig() { omi.reset(); check ("aucun appel fautif, blocs d'annulation et lecteurs fermes", project.errors == 0 && project.undoDepth == 0 && project.refresh == 0 && project.accessors == 0 && host.refs == 1); P = nullptr; }
    void load()
    {
        omi = std::make_unique<OmiAudioProcessor>(); omi->restoredFromState = true; omi->getVST3ClientExtensions()->setIHostApplication (&host); omi->setPlayHead (&head);
        omi->setParamValue ("bend", 0); omi->setParamValue ("trans", 0); omi->setParamValue ("fold", 0); omi->prepareToPlay (48000, 512); spin (250);
    }
    static void spin (int ms) { MessageManager::getInstance()->runDispatchLoopUntil (ms); }
    void block (const float* x, int n)
    {
        AudioBuffer<float> b (2, n); for (int c = 0; c < 2; ++c) if (x != nullptr) b.copyFrom (c, 0, x, n); else b.clear (c, 0, n);
        MidiBuffer m; omi->processBlock (b, m); for (const auto e : m) live.push_back ({ head.at + e.samplePosition / 48000.0, e.getMessage() }); head.at += n / 48000.0;
    }
    // transport en marche de « from » a la fin de x ; x = ce qu'Omi entend
    void roll (const std::vector<float>& x, double from, bool record)
    {
        head.at = from; head.playing = true; head.recording = record; project.state = record ? 5 : 1; project.play = from;
        if (record && itemFromStart) growing = project.addAudio (gtr, from, 0.01, file (x), "GTR-take.wav");
        spin (150);
        for (size_t i = 0; i + 512 <= x.size(); i += 512) { block (x.data() + i, 512); if (record && growing != nullptr) growing->len = head.at - from; }
        project.play = head.at;
    }
    void stop() { head.playing = head.recording = false; project.state = 0; }
    mock::Source file (const std::vector<float>& x, int channels = 1, int rate = 48000)
    { mock::Source s; s.file = "take_" + std::to_string (++files) + ".wav"; s.channels = channels; s.rate = rate; auto d = std::make_shared<std::vector<float>>(); for (float v : x) for (int c = 0; c < channels; ++c) d->push_back (v); s.data = d; return s; }
    // enregistrement complet : le clip audio arrive a l'arret, comme dans REAPER
    mock::Item* arrive (const std::vector<float>& x, double from, const std::string& name = "GTR-take.wav")
    {
        if (growing == nullptr) return project.addAudio (gtr, from, (double) x.size() / 48000.0, file (x), name);
        auto* i = growing; growing = nullptr; i->len = (double) x.size() / 48000.0; i->takes[0]->name = name; ++project.change; return i;
    }
    mock::Item* record (const std::vector<float>& x, double from) { roll (x, from, true); auto* i = arrive (x, from); stop(); return i; }
    bool wait (int ms = 8000) { spin (300); for (int t = 0; t < ms && omi->takes.percent() >= 0; t += 20) spin (20); spin (250); return omi->takes.percent() < 0; }
    int liveNotes (double a = -1e9, double b = 1e9) const { int n = 0; for (auto& m : live) n += m.second.isNoteOn() && m.first >= a && m.first < b; return n; }
    bool liveClean() const { int held = 0; for (auto& m : live) held += m.second.isNoteOn() ? 1 : m.second.isNoteOff() ? -1 : 0; return held == 0; }
};

static const std::vector<Hit> riff { { 0.50, 32, 0.45 }, { 1.00, 32, 0.20 }, { 1.25, 39, 0.20 }, { 1.50, 44, 0.45 }, { 2.00, 37, 0.45 }, { 2.50, 32, 0.95 }, { 3.50, 35, 0.40 } };
static bool matches (const std::vector<mock::Note>& n, double at, const std::vector<Hit>& hits = riff, double tolerance = 0.012)
{
    if (n.size() != hits.size()) { std::printf ("     %d notes\n", (int) n.size()); for (auto& q : n) std::printf ("     %.3f-%.3f %d\n", q.start, q.end, q.pitch); return false; }
    for (size_t i = 0; i < n.size(); ++i)
        if (n[i].pitch != hits[i].pitch || std::abs (n[i].start - at - hits[i].at) > tolerance || std::abs (n[i].end - at - hits[i].at - hits[i].len) > 0.06) { std::printf ("     note %d : %.4f-%.4f %d\n", (int) i, n[i].start, n[i].end, n[i].pitch); return false; }
    return true;
}

static void everything (int argc, char** argv)
{
    const auto x = guitar (riff, 4.2); const std::vector<float> quiet (48000, 0.0f);
    {
        std::printf ("Prise simple\n"); Rig r; auto* a = r.record (x, 10.0); check ("conversion terminee", r.wait());
        if (check ("un clip MIDI sur la piste de l'instrument, aucun sur le bus", r.bass->items.size() == 1 && r.project.tracks[1]->items.empty()))
        {
            auto* m = r.bass->items[0].get(); check ("memes bornes que le clip audio", std::abs (m->pos - a->pos) < 1e-9 && std::abs (m->len - a->len) < 1e-9);
            check ("notes, hauteurs, debuts et fins justes", matches (mock::notes (m), 10.0)); check ("nom, sans repetition du contenu", m->takes[0]->name == "Omi - GTR-take" && m->loop == 0);
        }
        check ("une seule etape d'annulation", r.project.undo.size() == 1); const auto msg = r.omi->takes.takeMessage(); check ("message : " + msg, msg.contains ("7 notes"));
        const int during = r.liveNotes(); check ("MIDI en direct pendant l'enregistrement (" + String (during) + " notes)", during >= 7);
        r.live.clear(); r.roll (x, 10.0, false); r.stop(); r.block (nullptr, 512); check ("lecture : le clip joue, le direct se tait", r.liveNotes() == 0 && r.liveClean());
        r.live.clear(); r.roll (x, 20.0, false); r.stop(); check ("lecture ailleurs : le direct joue", r.liveNotes() >= 7);
        r.live.clear(); r.head.at = 10.0; for (size_t i = 0; i + 512 <= x.size(); i += 512) r.block (x.data() + i, 512); check ("transport arrete sur le clip : le direct joue", r.liveNotes() >= 7);
        r.bass->items[0]->mute = 1; ++r.project.change; r.spin (250); r.live.clear(); r.roll (x, 10.0, false); r.stop(); check ("clip rendu muet par l'utilisateur : le direct revient", r.liveNotes() >= 7);
    }
    {
        std::printf ("Entree dans un clip au milieu d'une note tenue\n"); Rig r; const auto y = guitar ({ { 0.2, 32, 3.5 } }, 4.0); mock::newMidi (r.bass, 5.6, 6.2)->takes[0]->events = { { 0, 0, { 0x90, 40, 100 } }, { 480, 0, { 0x80, 40, 0 } } }; r.spin (300);
        r.roll (y, 5.0, false); r.stop(); double off = 0; for (auto& m : r.live) if (m.second.isNoteOff() && off == 0) off = m.first;
        check ("la note en direct s'arrete a l'entree du clip (" + String (off, 3) + " s)", std::abs (off - 5.6) < 0.012); if (! check ("elle reprend a la sortie", r.liveNotes (6.19, 6.4) == 1)) for (auto& m : r.live) std::printf ("     %.3f %s\n", m.first, m.second.getDescription().toRawUTF8());
    }
    {
        std::printf ("Reprises au meme endroit\n"); Rig r; r.record (x, 10.0); r.wait(); const auto y = guitar ({ { 0.5, 40, 0.5 }, { 1.2, 42, 0.5 } }, 4.2);
        const bool grow = std::exchange (itemFromStart, false); auto* first = r.bass->items[0].get(); r.roll (y, 10.0, true); itemFromStart = grow; check ("ancien clip muet pendant la nouvelle prise", first->mute == 1); check ("direct entendu pendant la nouvelle prise", r.liveNotes() >= 8);
        r.gtr->items[0]->takes.push_back (std::make_unique<mock::Take>()); auto* k = r.gtr->items[0]->takes[1].get(); k->item = r.gtr->items[0].get(); k->source = r.file (y); k->name = "GTR-take2.wav"; r.gtr->items[0]->current = 1; ++r.project.change; r.stop(); r.wait();
        check ("nouvelle prise dans le meme clip audio : l'ancien clip MIDI est remplace", r.bass->items.size() == 1 && matches (mock::notes (r.bass->items[0].get()), 10.0, { { 0.5, 40, 0.5 }, { 1.2, 42, 0.5 } }) && r.bass->items[0]->mute == 0);
        // retouche, puis reprise sur une partie seulement
        r.bass->items[0]->takes[0]->events[0].msg[1] = 41; r.bass->items[0]->takes[0]->events[1].msg[1] = 41; ++r.project.change; const auto z = guitar ({ { 0.1, 33, 0.4 } }, 0.8);
        r.record (z, 11.0); r.wait(); check ("reprise d'une partie : avant / ancien muet / nouveau / apres", r.bass->items.size() == 4);
        int muted = 0; mock::Item* fresh = nullptr; for (auto& i : r.bass->items) { muted += i->mute > 0; if (std::abs (i->pos - 11.0) < 1e-6 && i->mute == 0) fresh = i.get(); }
        check ("le clip retouche est garde, muet, seulement sous la reprise", muted == 1 && fresh != nullptr && matches (mock::notes (fresh), 11.0, { { 0.1, 33, 0.4 } }));
        r.record (z, 11.0); r.wait(); muted = 0; int at11 = 0; for (auto& i : r.bass->items) { muted += i->mute > 0; at11 += std::abs (i->pos - 11.0) < 1e-6; } check ("encore une reprise : pas d'empilement", r.bass->items.size() == 4 && muted == 1 && at11 == 2);
        r.omi->takes.takeMessage();
    }
    {
        const auto z = guitar ({ { 0.1, 33, 0.4 } }, 0.8);
        { Rig r; auto* a = r.record (x, 10.0); r.wait(); r.project.remove (a); r.record (z, 11.0); r.wait(); check ("premiere prise supprimee, nouvelle plus courte : aucun reste de l'ancien clip", r.bass->items.size() == 1 && std::abs (r.bass->items[0]->pos - 11.0) < 1e-6); }
        { Rig r; r.record (x, 10.0); r.wait(); r.record (z, 11.0); r.wait(); check ("premiere prise encore la : le reste de son clip est garde", r.bass->items.size() == 3); }
    }
    {
        std::printf ("Clip MIDI de l'utilisateur sous la prise\n"); Rig r; auto* own = mock::newMidi (r.bass, 8.0, 20.0); own->takes[0]->events = { { 0, 0, { 0x90, 40, 100 } }, { 960, 0, { 0x80, 40, 0 } } }; r.spin (250);
        r.roll (x, 10.0, true); const bool hid = own->mute == 1; int cut = 0; for (auto& m : r.live) cut += m.second.isAllNotesOff(); check ("sa note en cours est coupee au debut de la prise", cut == 1 && r.live.front().second.isAllNotesOff()); r.arrive (x, 10.0); r.stop(); r.wait(); check ("muet pendant la prise, puis rendu intact", hid && own->mute == 0 && own->len == 12.0 && own->ext.empty() && r.bass->items.size() == 2);
    }
    {
        std::printf ("Sans piste MIDI\n"); Rig r (false); r.record (x, 3.0); r.wait(); mock::Track* t = nullptr; for (auto& k : r.project.tracks) if (! k->items.empty() && k.get() != r.gtr) t = k.get();
        check ("piste MIDI creee sous celle d'Omi, reliee, avec le clip", t != nullptr && r.project.tracks[1].get() == t && t->name == "Omi - MIDI" && r.project.sends.back()->to == t && r.project.sends.back()->srcChan == -1 && matches (mock::notes (t->items[0].get()), 3.0) && r.project.undo.size() == 1);
    }
    {
        std::printf ("Footswitch et reglages\n"); { Rig r; r.omi->setParamValue ("active", 0); r.record (x, 1.0); r.wait (1000); check ("Omi OFF pendant toute la prise : pas de clip", r.bass->items.empty() && r.project.undo.empty()); }
        { Rig r; r.record (x, 10.0); r.wait(); r.omi->setParamValue ("active", 0); r.roll (x, 10.0, true); const bool heard = r.bass->items[0]->mute == 0; r.arrive (x, 10.0); r.stop(); r.wait (1000); check ("guitare refaite avec Omi OFF : le clip joue et ne change pas", heard && r.bass->items.size() == 1 && r.bass->items[0]->mute == 0 && r.project.undo.size() == 1); }
        { Rig r; r.omi->takes.recordItems = false; r.record (x, 1.0); r.wait (1000); check ("option decochee : pas de clip", r.bass->items.empty()); }
        { Rig r; r.gtr->v["I_RECARM"] = 0; r.roll (x, 1.0, true); r.project.addAudio (r.project.tracks[1].get(), 1.0, 4.2, r.file (x), "voice.wav"); r.stop(); r.wait (1000); check ("piste d'Omi pas armee : rien", r.bass->items.empty()); }
        {
            Rig r; r.head.at = 5.0; r.head.playing = r.head.recording = true; r.project.state = 5; r.project.play = 5.0; r.spin (150);
            for (size_t i = 0; i + 512 <= x.size(); i += 512) { if (i / 512 == 180) r.omi->setParamValue ("active", 0); if (i / 512 == 225) r.omi->setParamValue ("active", 1); r.block (x.data() + i, 512); }      // OFF de 1,92 a 2,4 s
            r.project.addAudio (r.gtr, 5.0, 4.2, r.file (x), "t.wav"); r.stop(); r.wait(); auto h = riff; h.erase (h.begin() + 4); check ("OFF pendant une note : cette note manque, les autres sont la", ! r.bass->items.empty() && matches (mock::notes (r.bass->items[0].get()), 5.0, h));
        }
        { Rig r; MemoryBlock mb; r.omi->takes.recordItems = false; r.omi->takes.itemsFirst = false; r.omi->getStateInformation (mb); r.omi->takes.recordItems = true; r.omi->takes.itemsFirst = true; r.omi->setStateInformation (mb.getData(), (int) mb.getSize()); check ("options enregistrees avec le projet", ! r.omi->takes.recordItems && ! r.omi->takes.itemsFirst); }
    }
    {
        std::printf ("Pitch bend\n"); Rig r; r.omi->setParamValue ("bend", 2); r.omi->setParamValue ("channel", 3); r.record (x, 10.0); r.wait(); const auto& ev = r.bass->items[0]->takes[0]->events; bool chan = true, rpn = false; int bends = 0;
        for (auto& e : ev) { chan = chan && (e.msg[0] & 15) == 2; bends += (e.msg[0] & 0xf0) == 0xe0; } for (size_t i = 0; i + 2 < ev.size(); ++i) rpn = rpn || (ev[i].msg[1] == 101 && ev[i].msg[2] == 0 && ev[i + 1].msg[1] == 100 && ev[i + 2].msg[1] == 6 && ev[i + 2].msg[2] == 2);
        check ("canal 3, plage +/-2 annoncee au debut (" + String (bends) + " points de bend)", chan && rpn); check ("notes justes", matches (mock::notes (r.bass->items[0].get()), 10.0));
    }
    {
        std::printf ("Clips deja enregistres\n"); Rig r; std::vector<mock::Item*> a; for (int i = 0; i < 4; ++i) a.push_back (r.project.addAudio (r.gtr, 10.0 * i, 4.2, r.file (x, i == 1 ? 2 : 1), "old" + std::to_string (i) + ".wav")); r.spin (250);
        check ("comptes : 0 selectionne, 4 sur la piste", r.omi->takes.audioItems (false) == 0 && r.omi->takes.audioItems (true) == 4); a[1]->selected = a[2]->selected = true;
        check ("2 selectionnes", r.omi->takes.convert (false) == 2); r.wait(); check ("deux clips, une etape d'annulation", r.bass->items.size() == 2 && r.project.undo.size() == 1 && matches (mock::notes (r.bass->items[0].get()), 10.0) && matches (mock::notes (r.bass->items[1].get()), 20.0));
        r.omi->takes.convert (true); r.wait(); check ("toute la piste : quatre clips, sans doublon", r.bass->items.size() == 4); const auto msg = r.omi->takes.takeMessage(); check ("message : " + msg, msg.contains ("4 MIDI items") && msg.contains ("28 notes"));
    }
    {
        std::printf ("Formats et cas de lecture\n");
        for (int rate : { 44100, 96000, 192000 }) { Rig r; const auto y = guitar (riff, 4.2, rate); auto* i = r.project.addAudio (r.gtr, 2.0, 4.2, r.file (y, 1, rate), "t.wav"); i->selected = true; r.spin (200); r.omi->takes.convert (false); r.wait(); check (String (rate) + " Hz", r.bass->items.size() == 1 && matches (mock::notes (r.bass->items[0].get()), 2.0)); }
        { Rig r; r.project.takeAccessorFails = true; r.record (x, 4.0); r.wait(); check ("prise illisible seule : lecture par la piste", r.bass->items.size() == 1 && matches (mock::notes (r.bass->items[0].get()), 4.0)); }
        { Rig r (true, { "MIDI_SetAllEvts" }); r.omi->setParamValue ("bend", 2); r.record (x, 4.0); r.wait(); check ("REAPER sans MIDI_SetAllEvts : ecriture note par note", r.bass->items.size() == 1 && matches (mock::notes (r.bass->items[0].get()), 4.0)); }
        { Rig r (true, { "CreateTakeAudioAccessor" }); check ("REAPER trop ancien : fonction absente, rien ne plante", ! r.omi->takes.available()); r.record (x, 4.0); r.wait (500); check ("pas de clip", r.bass->items.empty()); }
        { Rig r; r.project.bpm = 97.3; r.project.tempoChange = 12.0; r.project.bpm2 = 163.0; r.record (x, 10.0); r.wait(); check ("changement de tempo dans la prise : notes toujours calees", r.bass->items.size() == 1 && matches (mock::notes (r.bass->items[0].get()), 10.0)); }
        { Rig r; r.record (std::vector<float> (96000, 0.0f), 4.0); r.wait(); const auto msg = r.omi->takes.takeMessage(); check ("prise silencieuse : " + msg, r.bass->items.empty() && r.project.undo.empty() && msg.startsWith ("No note")); }
        { Rig r; r.project.timeOffset = 3600.0; r.record (x, 10.0); r.wait(); r.head.playing = true; r.project.state = 1; r.project.play = 10.0; r.head.at = 3610.0; r.block (x.data(), 512); r.spin (250); r.live.clear();
          r.head.at = 3610.0; for (size_t i = 0; i + 512 <= x.size(); i += 512) r.block (x.data() + i, 512); check ("projet qui demarre a 1 h : le direct se tait aussi", r.liveNotes() == 0); }
        { Rig r; r.gtr->v["I_FREEMODE"] = 2; r.roll (x, 6.0, true); auto* lane = r.arrive (x, 6.0, "a.wav"); lane->lane = 0; auto* comp = r.project.addAudio (r.gtr, 6.0, 4.2, lane->takes[0]->source, "a.wav"); comp->lane = 1; r.stop(); r.wait(); check ("couloirs fixes : seul le couloir qui joue", r.bass->items.size() == 1); }
    }
    {
        std::printf ("Imprevus\n");
        { Rig r; auto* i = r.record (x, 4.0); r.spin (230); r.project.remove (i); r.wait (1000); check ("annulation pendant la conversion : pas de clip, pas de message", r.bass->items.empty() && r.project.undo.empty() && r.omi->takes.takeMessage().isEmpty()); }
        { Rig r; r.record (x, 4.0); r.roll (x, 20.0, true); r.arrive (x, 20.0); r.stop(); r.wait(); check ("deux prises coup sur coup : deux clips", r.bass->items.size() == 2 && matches (mock::notes (r.bass->items[1].get()), 20.0)); }
        { Rig r; r.roll (x, 4.0, true); if (r.growing != nullptr) r.project.remove (r.growing); r.stop(); r.wait (1500); check ("prise effacee a l'arret : rien", r.bass->items.empty()); }
        { Rig r; r.record (x, 4.0); r.roll (x, 4.0, true); r.arrive (x, 4.0); r.stop(); r.wait(); check ("reprise immediate au meme endroit : un seul clip", r.bass->items.size() == 1 && matches (mock::notes (r.bass->items[0].get()), 4.0)); }
        { Rig r; r.roll (x, 4.0, true); r.stop(); r.spin (250); r.project.addAudio (r.gtr, 60.0, 4.2, r.file (x), "import.wav"); if (r.growing != nullptr) { r.project.remove (r.growing); } r.spin (600); check ("fichier importe ailleurs juste apres : pas converti", r.bass->items.empty() || (itemFromStart && r.bass->items.size() == 1)); }
        { Rig r; auto* old = r.project.addAudio (r.gtr, 30.0, 4.2, r.file (x), "old.wav"); r.omi.reset(); r.project.state = 5; r.load(); r.block (x.data(), 512); r.project.addAudio (r.gtr, 4.0, 4.2, r.file (x), "t.wav"); r.stop(); r.wait (800); check ("Omi insere pendant un enregistrement : aucun clip surprise", r.bass->items.empty()); ignoreUnused (old); }
        { Rig r; std::vector<float> lng; for (int i = 0; i < 40; ++i) lng.insert (lng.end(), x.begin(), x.end()); r.record (lng, 0.0); r.spin (260); const bool busy = r.omi->takes.percent() >= 0; r.omi.reset(); check ("Omi retire en pleine conversion", busy); }
        { Rig r; std::vector<float> lng; for (int i = 0; i < 40; ++i) lng.insert (lng.end(), x.begin(), x.end()); auto* i = r.project.addAudio (r.gtr, 0.0, (double) lng.size() / 48000.0, r.file (lng), "l.wav"); i->selected = true; r.spin (200); r.omi->takes.convert (false); r.spin (60); r.omi->takes.cancel(); r.spin (100); check ("conversion arretee au menu", r.omi->takes.percent() < 0 && r.bass->items.empty()); }
        { Rig r; mock::newMidi (r.bass, 0.0, 30.0)->takes[0]->events = { { 0, 0, { 0x90, 40, 100 } }, { 960, 0, { 0x80, 40, 0 } } }; r.spin (250); r.roll (x, 4.0, true); r.omi.reset(); check ("Omi retire pendant l'enregistrement : les clips muets reviennent", r.bass->items[0]->mute == 0); r.stop(); }
        { Rig r; auto* m = mock::newMidi (r.bass, 0.0, 30.0); m->takes[0]->events = { { 0, 0, { 0x90, 40, 100 } }, { 960, 0, { 0x80, 40, 0 } } }; m->mute = 1; m->ext["P_EXT:omi_hidden"] = "1"; ++r.project.change; r.spin (300); check ("projet recharge apres une coupure : clip remis en etat", m->mute == 0 && m->ext.empty()); }
    }
    {
        // le son tourne dans son propre thread pendant que REAPER enregistre, lit et modifie le projet (a lancer aussi avec -fsanitize=thread)
        std::printf ("Son et interface en parallele\n"); Rig r; struct Shared : AudioPlayHead { std::atomic<int> mode { 0 }; std::atomic<double> at { 0.0 }; Optional<PositionInfo> getPosition() const override { PositionInfo i; const int m = mode; i.setIsPlaying (m > 0); i.setIsRecording (m == 2); i.setTimeInSeconds (at.load()); return i; } } head;
        r.omi->setPlayHead (&head); std::atomic<bool> stop { false }; std::atomic<int> notesOverItem { 0 }, notesOff { 0 }, notesOn { 0 };
        std::thread audio ([&] { size_t p = 0; AudioBuffer<float> b (2, 256); MidiBuffer m; while (! stop) { for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, x.data() + p, 256); m.clear(); r.omi->processBlock (b, m); for (const auto e : m) { notesOn += e.getMessage().isNoteOn(); notesOff += e.getMessage().isNoteOff(); if (head.mode == 1 && e.getMessage().isNoteOn() && r.omi->uiOnItem) ++notesOverItem; }
                             p = (p + 256) % (x.size() / 256 * 256); if (head.mode > 0) head.at = head.at + 256 / 48000.0; std::this_thread::sleep_for (std::chrono::microseconds (400)); } });
        for (int k = 0; k < 4; ++k)
        {
            head.at = 10.0 * k; r.project.play = 10.0 * k; r.project.state = 5; head.mode = 2; r.spin (350); r.omi->setParamValue ("active", 0); r.spin (60); r.omi->setParamValue ("active", 1); r.spin (250); r.project.play = head.at; r.project.addAudio (r.gtr, 10.0 * k, 4.2, r.file (x), "p.wav"); r.project.state = 0; head.mode = 0; for (int t = 0; t < 1500 && (int) r.bass->items.size() <= k; ++t) r.spin (20);
            if ((int) r.bass->items.size() <= k) break;
            r.spin (250); head.at = 10.0 * k; r.project.play = 10.0 * k; r.project.state = 1; head.mode = 1; r.spin (250); r.bass->items.back()->mute = k % 2; ++r.project.change; r.spin (250); r.project.state = 0; head.mode = 0; r.spin (60);
        }
        stop = true; audio.join(); r.omi->setPlayHead (nullptr); check ("quatre prises : quatre clips, " + String (notesOn.load()) + " notes en direct, aucune sur un clip", r.bass->items.size() == 4 && notesOn > 20 && notesOverItem == 0);
    }
    if (argc > 1)
    {
        std::printf ("Vraie prise\n"); MemoryBlock mb; File (File::getCurrentWorkingDirectory().getChildFile (String (argv[1]))).loadFileAsData (mb); std::vector<float> y ((const float*) mb.getData(), (const float*) mb.getData() + mb.getSize() / 4);
        Rig r; auto* i = r.project.addAudio (r.gtr, 7.0, (double) y.size() / 48000.0, r.file (y), "real.wav"); i->selected = true; r.spin (200);
        const double t0 = Time::getMillisecondCounterHiRes(); r.omi->takes.convert (false); while (r.bass->items.empty() && Time::getMillisecondCounterHiRes() - t0 < 60000.0) r.spin (10); const double t1 = Time::getMillisecondCounterHiRes();
        omi::Transcriber t; auto s = r.omi->settingsNow(); s.feel = 0; const auto ref = t.run (y.data(), (long long) y.size(), 48000.0, s); const auto n = mock::notes (r.bass->items[0].get()); double worst = 0; bool same = n.size() == ref.notes.size();
        for (size_t k = 0; same && k < n.size(); ++k) { worst = jmax (worst, std::abs (n[k].start - 7.0 - ref.notes[k].start)); same = n[k].pitch == ref.notes[k].pitch; }
        check (String (y.size() / 48000.0, 1) + " s en " + String ((t1 - t0) / 1000.0, 2) + " s, " + String ((int) n.size()) + " notes, ecart d'ecriture " + String (worst * 1000, 2) + " ms", same && worst < 0.001);
    }
}

// captures de la fenetre dans REAPER : enregistrement, lecture sur un clip, conversion, resultat (apercu, notice)
static void shots (const String& folder)
{
    const auto x = guitar (riff, 4.2); Rig r; std::unique_ptr<AudioProcessorEditor> window (r.omi->createEditor()); auto* ed = static_cast<OmiAudioProcessorEditor*> (window.get()); ed->setScaledHeight (OmiAudioProcessorEditor::refH); ed->forceRenderScale (2.0f);
    r.omi->applyFactoryPreset (2);
    auto shot = [&] (const char* name)
    {
        for (int i = 0; i < 20; ++i) ed->tickForCapture();
        const auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f); File f (File::getCurrentWorkingDirectory().getChildFile (folder).getChildFile (name)); f.deleteFile(); FileOutputStream os (f); PNGImageFormat().writeImageToStream (img, os);
    };
    r.head.at = 10.0; r.head.playing = r.head.recording = true; r.project.state = 5; r.project.play = 10.0; r.spin (200);
    for (size_t i = 0; i + 512 <= 81000; i += 512) r.block (x.data() + i, 512); r.spin (120); shot ("omi_rec.png");
    r.arrive (x, 10.0); r.stop(); r.spin (300); while (r.bass->items.empty()) r.spin (10); r.spin (60); shot ("omi_made.png"); r.spin (7000);
    r.head.at = 10.0; r.head.playing = true; r.project.state = 1; r.spin (200); for (size_t i = 0; i + 512 <= 81000; i += 512) r.block (x.data() + i, 512); r.spin (120); shot ("omi_item.png"); r.stop();
}

int main (int argc, char** argv)
{
    ScopedJuceInitialiser_GUI init;
    if (argc > 2 && String (argv[1]) == "--shots") { shots (argv[2]); return 0; }
    if (argc > 1 && String (argv[1]) == "--menu")          // fenetre reelle avec le menu de l'ecran ouvert (capture de l'affichage)
    {
        Desktop::getInstance().setGlobalScaleFactor (2.0f); const auto x = guitar (riff, 4.2); Rig r; r.bass->fx[0] = "VST3i: Bass"; for (int i = 0; i < 3; ++i) r.project.addAudio (r.gtr, 10.0 * i, 4.2, r.file (x), "t.wav")->selected = i > 0; std::unique_ptr<AudioProcessorEditor> ed (r.omi->createEditor());
        ed->setTopLeftPosition (5, 5); ed->addToDesktop (0); ed->setVisible (true); r.spin (1500); static_cast<OmiAudioProcessorEditor*> (ed.get())->setScaledHeight (650); r.spin (500); Desktop::setMousePosition ({ 20, 20 }); r.spin (200); const auto t = Time::getCurrentTime();
        ed->mouseDown (MouseEvent (Desktop::getInstance().getMainMouseSource(), { 200.0f, 120.0f }, ModifierKeys::leftButtonModifier, 1.0f, 0, 0, 0, 0, ed.get(), ed.get(), t, { 200.0f, 120.0f }, t, 1, false)); r.spin (4000); PopupMenu::dismissAllActiveMenus(); r.spin (200); return 0;
    }
    if (argc > 2 && String (argv[1]) == "--long")          // prise tres longue : duree, memoire, fluidite de l'interface (plus long passage du timer)
    {
        const double minutes = String (argv[2]).getDoubleValue(); std::vector<Hit> h; for (int i = 0; i < 200; ++i) h.push_back ({ i * 0.3, 32 + (i * 5) % 12, 0.28 }); const auto part = guitar (h, 60.0); std::vector<float> y; y.reserve ((size_t) (minutes * 60 * 48000) + part.size());
        while (y.size() < (size_t) (minutes * 60 * 48000)) y.insert (y.end(), part.begin(), part.end());
        auto memory = [] { StringArray l; l.addLines (File ("/proc/self/status").loadFileAsString()); for (auto& k : l) if (k.startsWith ("VmRSS")) return k.retainCharacters ("0123456789").getIntValue() / 1024; return 0; };
        Rig r; auto* i = r.project.addAudio (r.gtr, 0.0, (double) y.size() / 48000.0, r.file (y), "long.wav"); std::vector<float>().swap (y); i->selected = true; r.spin (300); const int before = memory(); int most = before; double worst = 0; const double t0 = Time::getMillisecondCounterHiRes();
        r.omi->takes.convert (false); while (r.bass->items.empty() && Time::getMillisecondCounterHiRes() - t0 < 600000.0) { const double a = Time::getMillisecondCounterHiRes(); r.spin (1); worst = jmax (worst, Time::getMillisecondCounterHiRes() - a); most = jmax (most, memory()); }
        std::printf ("%.0f min : %.1f s, %d notes, memoire +%d Mo, plus long passage de l'interface %.0f ms\n", minutes, (Time::getMillisecondCounterHiRes() - t0) / 1000.0, (int) mock::notes (r.bass->items[0].get()).size(), most - before, worst); return 0;
    }
    for (bool early : { false, true }) { itemFromStart = early; std::printf ("\n=== clip audio %s\n", early ? "cree des le debut de l'enregistrement" : "cree a l'arret"); everything (argc, argv); }
    std::printf ("\n%d / %d\n", passed, total); return passed == total ? 0 : 1;
}
