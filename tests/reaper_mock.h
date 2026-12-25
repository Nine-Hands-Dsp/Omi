// Imitation de REAPER pour les tests d'Omi : projet, pistes, envois, clips, prises, lecture audio, MIDI (format de MIDI_SetAllEvts), annulation.
// Volontairement stricte : tout appel hors du thread principal, pointeur efface ou parametre inconnu est compte comme une erreur.
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <pluginterfaces/base/ftypes.h>
#include <pluginterfaces/base/funknown.h>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace mock
{
struct Source { std::string file; int channels = 1, rate = 48000; std::shared_ptr<std::vector<float>> data; bool unreadable = false; };      // data : voies entrelacees
struct Event { long long tick; char flag; std::vector<unsigned char> msg; };
struct Item; struct Track;
struct Take { std::string name; bool midi = false; Source source; double offset = 0, vol = 1; std::vector<Event> events; long long endTick = 0; Item* item = nullptr; };
struct Item { Track* track = nullptr; double pos = 0, len = 0, vol = 1, mute = 0, loop = 1, lane = 0; bool selected = false; std::vector<std::unique_ptr<Take>> takes; size_t current = 0; std::map<std::string, std::string> ext; };
struct Send { Track* from; Track* to; double srcChan = 0, midi = 0; };
struct Track { std::string name, guid; std::vector<std::unique_ptr<Item>> items; std::vector<std::string> fx; std::map<std::string, double> v { { "I_NCHAN", 2 } }; int instrument = -1; };
struct Accessor { Take* take = nullptr; Track* track = nullptr; };

struct Project
{
    std::vector<std::unique_ptr<Track>> tracks; std::vector<std::unique_ptr<Send>> sends;
    int state = 0, change = 1, errors = 0, undoDepth = 0, refresh = 0, accessors = 0; double play = 0, timeOffset = 0, bpm = 120, tempoChange = 1e9, bpm2 = 120;
    std::vector<std::string> undo; std::set<std::string> missing; std::thread::id mainThread = std::this_thread::get_id(); Track* omi = nullptr; int guid = 0; bool takeAccessorFails = false;

    void fail (const std::string& s) { ++errors; std::printf ("   MOCK : %s\n", s.c_str()); }
    Track* addTrack (const std::string& name, int at = -1)
    {
        auto t = std::make_unique<Track>(); t->name = name; t->guid = "{TRACK-" + std::to_string (++guid) + "}"; auto* p = t.get();
        tracks.insert (at < 0 ? tracks.end() : tracks.begin() + std::min (at, (int) tracks.size()), std::move (t)); ++change; return p;
    }
    Send* addSend (Track* a, Track* b, double chan, double midi) { sends.push_back (std::make_unique<Send> (Send { a, b, chan, midi })); ++change; return sends.back().get(); }
    Item* addAudio (Track* t, double pos, double len, const Source& s, const std::string& name)
    {
        auto i = std::make_unique<Item>(); i->track = t; i->pos = pos; i->len = len; auto k = std::make_unique<Take>(); k->name = name; k->source = s; k->item = i.get(); i->takes.push_back (std::move (k));
        auto* p = i.get(); t->items.push_back (std::move (i)); sort (t); ++change; return p;
    }
    void sort (Track* t) { std::stable_sort (t->items.begin(), t->items.end(), [] (auto& a, auto& b) { return a->pos < b->pos; }); }
    bool isTrack (void* p) const { for (auto& t : tracks) if (t.get() == p) return true; return false; }
    Item* isItem (void* p) const { for (auto& t : tracks) for (auto& i : t->items) if (i.get() == p) return i.get(); return nullptr; }
    Take* isTake (void* p) const { for (auto& t : tracks) for (auto& i : t->items) for (auto& k : i->takes) if (k.get() == p) return k.get(); return nullptr; }
    void remove (Item* i) { auto& v = i->track->items; for (size_t k = 0; k < v.size(); ++k) if (v[k].get() == i) { graves.push_back (std::move (v[k])); v.erase (v.begin() + (long) k); ++change; return; } }
    std::vector<std::unique_ptr<Item>> graves;          // memoire gardee : un acces apres effacement est signale, pas un plantage
    // temps <-> noires (un changement de tempo possible)
    double beats (double t) const { return t <= tempoChange ? t * bpm / 60.0 : tempoChange * bpm / 60.0 + (t - tempoChange) * bpm2 / 60.0; }
    double seconds (double b) const { const double c = tempoChange * bpm / 60.0; return b <= c ? b * 60.0 / bpm : tempoChange + (b - c) * 60.0 / bpm2; }
};
inline Project* P = nullptr;

inline Item* I (void* p, const char* f) { auto* i = P->isItem (p); if (i == nullptr) P->fail (std::string (f) + " : clip invalide"); return i; }
inline Take* K (void* p, const char* f) { auto* i = P->isTake (p); if (i == nullptr) P->fail (std::string (f) + " : prise invalide"); return i; }
inline Track* T (void* p, const char* f) { if (! P->isTrack (p)) { P->fail (std::string (f) + " : piste invalide"); return nullptr; } return static_cast<Track*> (p); }
inline void here (const char* f) { if (std::this_thread::get_id() != P->mainThread) P->fail (std::string (f) + " hors du thread principal"); }

struct Note { double start, end; int pitch, vel; bool operator< (const Note& o) const { return start < o.start; } };
// notes d'une prise MIDI, en secondes du projet
inline std::vector<Note> notes (const Item* i)
{
    std::vector<Note> out; const auto& k = *i->takes[i->current]; const double b0 = P->beats (i->pos); std::map<int, Note> on;
    for (const auto& e : k.events)
    {
        const double t = P->seconds (b0 + (double) e.tick / 960.0); const int st = e.msg[0] & 0xf0;
        if (st == 0x90 && e.msg[2] > 0) { if (on.count (e.msg[1])) P->fail ("note deja tenue"); on[e.msg[1]] = { t, -1, e.msg[1], e.msg[2] }; }
        else if (st == 0x80 || st == 0x90) { if (! on.count (e.msg[1])) P->fail ("fin de note sans note"); else { auto q = on[e.msg[1]]; q.end = t; out.push_back (q); on.erase (e.msg[1]); } }
    }
    if (! on.empty()) P->fail ("note jamais finie");
    std::sort (out.begin(), out.end()); return out;
}
inline Item* newMidi (Track* t, double a, double b)
{
    auto i = std::make_unique<Item>(); i->track = t; i->pos = a; i->len = b - a; auto k = std::make_unique<Take>(); k->midi = true; k->item = i.get();
    k->endTick = std::llround ((P->beats (b) - P->beats (a)) * 960.0); i->takes.push_back (std::move (k)); auto* p = i.get(); t->items.push_back (std::move (i)); P->sort (t); ++P->change; return p;
}

inline void* api (const std::string& name)
{
    static std::map<std::string, void*> f;
    if (f.empty())
    {
       #define FN(ret, nm, args, ...) f[#nm] = reinterpret_cast<void*> (+[] args -> ret { here (#nm); __VA_ARGS__ })
        FN (int, GetPlayStateEx, (void*), return P->state;);
        FN (double, GetPlayPosition2Ex, (void*), return P->play;);
        FN (double, GetProjectTimeOffset, (void*, bool), return P->timeOffset;);
        FN (int, GetProjectStateChangeCount, (void*), return P->change;);
        FN (bool, ValidatePtr2, (void*, void* p, const char* t), const std::string s (t); return s == "MediaItem*" ? P->isItem (p) != nullptr : s == "MediaItem_Take*" ? P->isTake (p) != nullptr : s == "MediaTrack*" ? P->isTrack (p) : (P->fail ("ValidatePtr2 : " + s), false););
        FN (void*, GetMainHwnd, (), return nullptr;);
        FN (const char*, GetAppVersion, (), return "7.99/mock";);
        FN (void, UpdateArrange, (), );
        FN (void, PreventUIRefresh, (int n), P->refresh += n;);
        FN (void, Undo_BeginBlock2, (void*), ++P->undoDepth;);
        FN (void, Undo_EndBlock2, (void*, const char* d, int), --P->undoDepth; ++P->change; P->undo.push_back (d););
        // pistes
        FN (double, GetMediaTrackInfo_Value, (void* p, const char* n), auto* t = T (p, "GetMediaTrackInfo_Value"); if (t == nullptr) return 0.0; const std::string s (n);
            if (s == "IP_TRACKNUMBER") { for (size_t i = 0; i < P->tracks.size(); ++i) if (P->tracks[i].get() == t) return (double) i + 1; }
            return t->v.count (s) ? t->v[s] : 0.0;);
        FN (bool, SetMediaTrackInfo_Value, (void* p, const char* n, double v), if (auto* t = T (p, "SetMediaTrackInfo_Value")) t->v[n] = v; return true;);
        FN (bool, GetSetMediaTrackInfo_String, (void* p, const char* n, char* b, bool set), auto* t = T (p, "GetSetMediaTrackInfo_String"); if (t == nullptr) return false; const std::string s (n);
            if (s == "GUID" && ! set) { std::strcpy (b, t->guid.c_str()); return true; } if (s == "P_NAME") { if (set) t->name = b; else std::strcpy (b, t->name.c_str()); return true; } P->fail ("GetSetMediaTrackInfo_String : " + s); return false;);
        FN (int, CountTracks, (void*), return (int) P->tracks.size(););
        FN (void*, GetTrack, (void*, int i), return i >= 0 && i < (int) P->tracks.size() ? P->tracks[(size_t) i].get() : nullptr;);
        FN (void, InsertTrackAtIndex, (int i, bool), P->addTrack ("", i););
        FN (void, InsertTrackInProject, (void*, int i, int), P->addTrack ("", i););
        FN (int, CreateTrackSend, (void* a, void* b), T (a, "CreateTrackSend"); T (b, "CreateTrackSend"); P->addSend (static_cast<Track*> (a), static_cast<Track*> (b), 0, 0); int n = 0; for (auto& s : P->sends) n += s->from == a; return n - 1;);
        FN (int, GetTrackNumSends, (void* p, int c), int n = 0; for (auto& s : P->sends) n += c < 0 ? s->to == p : s->from == p; return n;);
        static auto nth = [] (void* p, int c, int i) -> Send* { for (auto& s : P->sends) if ((c < 0 ? s->to : s->from) == p && i-- == 0) return s.get(); P->fail ("envoi inconnu"); return nullptr; };
        FN (double, GetTrackSendInfo_Value, (void* p, int c, int i, const char* n), auto* s = nth (p, c, i); if (s == nullptr) return 0.0; const std::string k (n); return k == "I_SRCCHAN" ? s->srcChan : k == "I_MIDIFLAGS" ? s->midi : (P->fail ("GetTrackSendInfo_Value : " + k), 0.0););
        FN (bool, SetTrackSendInfo_Value, (void* p, int c, int i, const char* n, double v), auto* s = nth (p, c, i); if (s == nullptr) return false; const std::string k (n); if (k == "I_SRCCHAN") s->srcChan = v; else if (k == "I_MIDIFLAGS") s->midi = v; else P->fail ("SetTrackSendInfo_Value : " + k); return true;);
        FN (void*, GetSetTrackSendInfo, (void* p, int c, int i, const char* n, void*), auto* s = nth (p, c, i); if (s == nullptr) return nullptr; const std::string k (n); return k == "P_DESTTRACK" ? s->to : k == "P_SRCTRACK" ? s->from : nullptr;);
        FN (int, TrackFX_GetInstrument, (void* p), auto* t = T (p, "TrackFX_GetInstrument"); return t ? t->instrument : -1;);
        FN (int, TrackFX_GetCount, (void* p), auto* t = T (p, "TrackFX_GetCount"); return t ? (int) t->fx.size() : 0;);
        FN (bool, TrackFX_GetFXName, (void* p, int i, char* b, int), auto* t = T (p, "TrackFX_GetFXName"); std::strcpy (b, t->fx[(size_t) i].c_str()); return true;);
        FN (int, TrackFX_AddByName, (void* p, const char* n, bool, int), auto* t = T (p, "TrackFX_AddByName"); t->fx.push_back (n); t->instrument = 0; return 0;);
        FN (void, TrackFX_Show, (void*, int, int), ); FN (void, SetOnlyTrackSelected, (void*), ); FN (void, Main_OnCommand, (int, int), ); FN (void, TrackList_AdjustWindows, (bool), );
        // clips
        FN (int, CountTrackMediaItems, (void* p), auto* t = T (p, "CountTrackMediaItems"); return t ? (int) t->items.size() : 0;);
        FN (void*, GetTrackMediaItem, (void* p, int i), auto* t = T (p, "GetTrackMediaItem"); return t && i < (int) t->items.size() ? t->items[(size_t) i].get() : nullptr;);
        FN (int, CountSelectedMediaItems, (void*), int n = 0; for (auto& t : P->tracks) for (auto& i : t->items) n += i->selected; return n;);
        FN (void*, GetSelectedMediaItem, (void*, int k), for (auto& t : P->tracks) for (auto& i : t->items) if (i->selected && k-- == 0) return i.get(); return nullptr;);
        FN (void*, GetMediaItem_Track, (void* p), auto* i = I (p, "GetMediaItem_Track"); return i ? i->track : nullptr;);
        FN (double, GetMediaItemInfo_Value, (void* p, const char* n), auto* i = I (p, "GetMediaItemInfo_Value"); if (i == nullptr) return 0.0; const std::string s (n);
            if (s == "D_POSITION") return i->pos; if (s == "D_LENGTH") return i->len; if (s == "D_VOL") return i->vol; if (s == "B_MUTE") return i->mute; if (s == "C_LANEPLAYS") return i->lane; P->fail ("GetMediaItemInfo_Value : " + s); return 0.0;);
        FN (bool, SetMediaItemInfo_Value, (void* p, const char* n, double v), auto* i = I (p, "SetMediaItemInfo_Value"); if (i == nullptr) return false; const std::string s (n); if (s == "B_MUTE") i->mute = v; else if (s == "B_LOOPSRC") i->loop = v; else P->fail ("SetMediaItemInfo_Value : " + s); return true;);
        FN (bool, GetSetMediaItemInfo_String, (void* p, const char* n, char* b, bool set), auto* i = I (p, "GetSetMediaItemInfo_String"); if (i == nullptr) return false; const std::string s (n); if (s.rfind ("P_EXT:", 0) != 0) { P->fail ("GetSetMediaItemInfo_String : " + s); return false; }
            if (set) { if (*b == 0) i->ext.erase (s); else i->ext[s] = b; return true; } if (! i->ext.count (s)) return false; std::strcpy (b, i->ext[s].c_str()); return true;);
        FN (bool, DeleteTrackMediaItem, (void* t, void* p), auto* i = I (p, "DeleteTrackMediaItem"); if (i == nullptr || i->track != t) return false; P->remove (i); return true;);
        FN (void*, SplitMediaItem, (void* p, double at), auto* i = I (p, "SplitMediaItem"); if (i == nullptr || at <= i->pos || at >= i->pos + i->len) return nullptr;
            auto r = std::make_unique<Item>(); r->track = i->track; r->pos = at; r->len = i->pos + i->len - at; r->vol = i->vol; r->mute = i->mute; r->ext = i->ext; r->loop = i->loop; r->current = i->current; const long long cut = std::llround ((P->beats (at) - P->beats (i->pos)) * 960.0);
            for (auto& k : i->takes) { auto q = std::make_unique<Take> (*k); q->item = r.get(); q->offset += at - i->pos;
                if (k->midi) { std::vector<Event> a, b; for (auto& e : k->events) if (e.tick < cut) a.push_back (e); else b.push_back ({ e.tick - cut, e.flag, e.msg });
                    std::map<int, bool> held; for (auto& e : a) if ((e.msg[0] & 0xf0) == 0x90) held[e.msg[1]] = true; else if ((e.msg[0] & 0xf0) == 0x80) held.erase (e.msg[1]);
                    for (auto& h : held) { a.push_back ({ cut, 0, { 0x80, (unsigned char) h.first, 0 } }); for (size_t n = 0; n < b.size(); ++n) if ((b[n].msg[0] & 0xf0) == 0x80 && b[n].msg[1] == h.first) { b.erase (b.begin() + (long) n); break; } }
                    q->endTick = k->endTick - cut; k->endTick = cut; k->events = a; q->events = b; }
                r->takes.push_back (std::move (q)); }
            i->len = at - i->pos; auto* out = r.get(); i->track->items.push_back (std::move (r)); P->sort (i->track); ++P->change; return out;);
        // prises
        FN (void*, GetActiveTake, (void* p), auto* i = I (p, "GetActiveTake"); return i && i->current < i->takes.size() ? i->takes[i->current].get() : nullptr;);
        FN (int, CountTakes, (void* p), auto* i = I (p, "CountTakes"); return i ? (int) i->takes.size() : 0;);
        FN (void*, GetTake, (void* p, int k), auto* i = I (p, "GetTake"); return i && k < (int) i->takes.size() ? i->takes[(size_t) k].get() : nullptr;);
        FN (bool, TakeIsMIDI, (void* p), auto* k = K (p, "TakeIsMIDI"); return k && k->midi;);
        FN (double, GetMediaItemTakeInfo_Value, (void* p, const char* n), auto* k = K (p, "GetMediaItemTakeInfo_Value"); if (std::string (n) != "D_VOL") P->fail (std::string ("GetMediaItemTakeInfo_Value : ") + n); return k ? k->vol : 0.0;);
        FN (bool, GetSetMediaItemTakeInfo_String, (void* p, const char* n, char* b, bool set), auto* k = K (p, "GetSetMediaItemTakeInfo_String"); if (k == nullptr || std::string (n) != "P_NAME") return false; if (set) k->name = b; else std::strcpy (b, k->name.c_str()); return true;);
        FN (void*, GetMediaItemTake_Source, (void* p), auto* k = K (p, "GetMediaItemTake_Source"); return k ? &k->source : nullptr;);
        FN (void*, GetMediaSourceParent, (void*), return nullptr;);
        FN (void, GetMediaSourceFileName, (void* s, char* b, int n), std::snprintf (b, (size_t) n, "%s", static_cast<Source*> (s)->file.c_str()););
        FN (int, GetMediaSourceNumChannels, (void* s), return static_cast<Source*> (s)->channels;);
        FN (int, GetMediaSourceSampleRate, (void* s), return static_cast<Source*> (s)->rate;);
        // son : une prise se lit en temps relatif au clip, avec son vrai nombre de voies ; apres la fin du clip, rien n'est ecrit
        FN (void*, CreateTakeAudioAccessor, (void* p), auto* k = K (p, "CreateTakeAudioAccessor"); if (k == nullptr) return nullptr; ++P->accessors; return new Accessor { k, nullptr };);
        FN (void*, CreateTrackAudioAccessor, (void* p), auto* t = T (p, "CreateTrackAudioAccessor"); if (t == nullptr) return nullptr; ++P->accessors; return new Accessor { nullptr, t };);
        FN (void, DestroyAudioAccessor, (void* p), --P->accessors; delete static_cast<Accessor*> (p););
        FN (double, GetAudioAccessorStartTime, (void*), return 0.0;);
        static auto sample = [] (const Take& k, double t, int c) -> double      // t : secondes dans le clip (interpolation lineaire)
        {
            const auto& s = k.source; if (s.data == nullptr) return 0; const double x = (t + k.offset) * s.rate; const auto i = (long long) std::floor (x + 1e-6); const double f = std::max (0.0, x - (double) i); const auto n = (long long) s.data->size() / s.channels;
            auto at = [&] (long long j) { return j >= 0 && j < n ? (double) (*s.data)[(size_t) (j * s.channels + c)] : 0.0; }; return at (i) + (f > 1e-5 ? f * (at (i + 1) - at (i)) : 0.0);
        };
        FN (int, GetAudioAccessorSamples, (void* p, int rate, int ch, double t0, int n, double* out), auto* a = static_cast<Accessor*> (p);
            if (a->take != nullptr)
            {
                if (P->takeAccessorFails || a->take->source.unreadable) return -1;
                auto* k = K (a->take, "GetAudioAccessorSamples"); if (k == nullptr) return -1; if (ch != k->source.channels) { P->fail ("nombre de voies"); return -1; } bool any = false;
                for (int i = 0; i < n; ++i) { const double t = t0 + (double) i / rate; if (t >= k->item->len) { for (int j = i * ch; j < n * ch; ++j) if (out[j] == 0.0) {} break; } for (int c = 0; c < ch; ++c) out[i * ch + c] = sample (*k, t, c); any = true; }
                return any ? 1 : 0;
            }
            for (int i = 0; i < n; ++i) for (int c = 0; c < ch; ++c) { const double t = t0 + (double) i / rate; double v = 0; for (auto& it : a->track->items) if (it->mute < 0.5 && t >= it->pos && t < it->pos + it->len && ! it->takes[it->current]->midi) v += it->vol * sample (*it->takes[it->current], t - it->pos, std::min (c, it->takes[it->current]->source.channels - 1)); out[i * ch + c] = v; }
            return 1;);
        // MIDI
        FN (void*, CreateNewMIDIItemInProj, (void* p, double a, double b, const bool* qn), auto* t = T (p, "CreateNewMIDIItemInProj"); if (t == nullptr || qn != nullptr || b <= a) return nullptr; return newMidi (t, a, b););
        FN (double, MIDI_GetPPQPosFromProjTime, (void* p, double t), auto* k = K (p, "MIDI_GetPPQPosFromProjTime"); return k ? (P->beats (t) - P->beats (k->item->pos)) * 960.0 : 0.0;);
        FN (int, MIDI_CountEvts, (void* p, int* n, int* cc, int* x), auto* k = K (p, "MIDI_CountEvts"); *n = *cc = *x = 0; if (k) for (auto& e : k->events) { const int s = e.msg[0] & 0xf0; if (s == 0x90 && e.msg[2] > 0) ++*n; else if (s == 0xb0 || s == 0xe0) ++*cc; } return *n + *cc;);
        FN (bool, MIDI_GetAllEvts, (void* p, char* b, int* size), auto* k = K (p, "MIDI_GetAllEvts"); if (k == nullptr) return false; std::vector<char> o; long long now = 0;
            auto put = [&] (long long tick, char flag, const std::vector<unsigned char>& m) { int off = (int) (tick - now), len = (int) m.size(); now = tick; const size_t q = o.size(); o.resize (q + 9 + m.size()); std::memcpy (&o[q], &off, 4); o[q + 4] = flag; std::memcpy (&o[q + 5], &len, 4); std::memcpy (&o[q + 9], m.data(), m.size()); };
            for (auto& e : k->events) put (e.tick, e.flag, e.msg); put (k->endTick, 0, { 0xb0, 0x7b, 0 }); if ((int) o.size() > *size) return false; std::memcpy (b, o.data(), o.size()); *size = (int) o.size(); return true;);
        FN (bool, MIDI_SetAllEvts, (void* p, const char* b, int size), auto* k = K (p, "MIDI_SetAllEvts"); if (k == nullptr) return false; std::vector<Event> ev; long long now = 0;
            for (int q = 0; q < size;) { if (q + 9 > size) { P->fail ("MIDI tronque"); return false; } int off, len; std::memcpy (&off, b + q, 4); const char flag = b[q + 4]; std::memcpy (&len, b + q + 5, 4); if (off < 0 || len < 0 || q + 9 + len > size) { P->fail ("evenement MIDI illisible"); return false; }
                now += off; ev.push_back ({ now, flag, std::vector<unsigned char> (b + q + 9, b + q + 9 + len) }); q += 9 + len; }
            if (ev.empty() || ev.back().msg != std::vector<unsigned char> { 0xb0, 0x7b, 0 }) { P->fail ("fin de clip MIDI absente"); return false; }
            if (ev.back().tick != k->endTick) P->fail ("longueur du MIDI changee"); ev.pop_back(); k->events = ev; ++P->change; return true;);
        FN (bool, MIDI_InsertNote, (void* p, bool, bool, double a, double e, int c, int n, int v, const bool*), auto* k = K (p, "MIDI_InsertNote"); if (e <= a) P->fail ("note vide"); k->events.push_back ({ std::llround (a), 0, { (unsigned char) (0x90 | c), (unsigned char) n, (unsigned char) v } }); k->events.push_back ({ std::llround (e), 0, { (unsigned char) (0x80 | c), (unsigned char) n, 0 } }); return true;);
        FN (bool, MIDI_InsertCC, (void* p, bool, bool, double t, int st, int c, int a, int b), auto* k = K (p, "MIDI_InsertCC"); k->events.push_back ({ std::llround (t), 0, { (unsigned char) (st | c), (unsigned char) a, (unsigned char) b } }); return true;);
        FN (void, MIDI_DisableSort, (void* p), K (p, "MIDI_DisableSort"););
        FN (void, MIDI_Sort, (void* p), auto* k = K (p, "MIDI_Sort"); std::stable_sort (k->events.begin(), k->events.end(), [] (const Event& a, const Event& b) { auto o = [] (const Event& e) { const int s = e.msg[0] & 0xf0; return s == 0x80 ? 0 : s == 0x90 ? 2 : 1; }; return a.tick != b.tick ? a.tick < b.tick : o (a) < o (b); }););
        FN (bool, MIDI_GetHash, (void* p, bool, char* b, int n), auto* k = K (p, "MIDI_GetHash"); if (k == nullptr) return false; size_t h = 1469598103934665603ull; for (auto& e : k->events) { h = (h ^ (size_t) e.tick) * 1099511628211ull; for (auto x : e.msg) h = (h ^ x) * 1099511628211ull; } std::snprintf (b, (size_t) n, "%zx", h); return true;);
       #undef FN
    }
    if (P->missing.count (name)) return nullptr;
    const auto it = f.find (name); return it == f.end() ? nullptr : it->second;
}

// l'objet que REAPER donne aux plugins VST3
class Host : public Steinberg::FUnknown
{
public:
    // meme ordre que IReaperHostApplication
    Steinberg::tresult PLUGIN_API queryInterface (const Steinberg::TUID iid, void** obj) override
    {
        static const Steinberg::FUID reaper (0x79655E36, 0x77EE4267, 0xA573FEF7, 0x4912C27C);
        if (Steinberg::FUnknownPrivate::iidEqual (iid, reaper)) { *obj = this; ++refs; return Steinberg::kResultOk; }
        *obj = nullptr; return Steinberg::kNoInterface;
    }
    Steinberg::uint32 PLUGIN_API addRef() override  { return ++refs; }
    Steinberg::uint32 PLUGIN_API release() override { return --refs; }
    virtual void* PLUGIN_API getReaperApi (Steinberg::CStringA n)       { return api (n); }
    virtual void* PLUGIN_API getReaperParent (Steinberg::uint32 w)      { return w == 1 ? (void*) P->omi : w == 3 ? (void*) P : nullptr; }
    virtual void* PLUGIN_API reaperExtended (Steinberg::uint32, void*, void*, void*) { return nullptr; }
    virtual ~Host() = default;
    std::atomic<Steinberg::uint32> refs { 1 };
};
} // namespace mock
