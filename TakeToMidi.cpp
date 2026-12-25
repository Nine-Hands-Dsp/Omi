#include "TakeToMidi.h"
#include "ReaperBridge.h"
#include "OmiTranscribe.h"
#include "NineHandsFolder.h"
#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <set>
#include <type_traits>
#include <utility>
#include <vector>

#if JUCE_WINDOWS
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#elif JUCE_MAC
 #include <objc/message.h>
 #include <objc/runtime.h>
#endif

namespace omi
{
namespace
{
//==============================================================================
// fonctions de l'API de REAPER utilisees (pistes, clips et prises sont des pointeurs opaques)
struct Api
{
    int    (*GetPlayStateEx) (void*) = nullptr;
    double (*GetPlayPosition2Ex) (void*) = nullptr;
    double (*GetProjectTimeOffset) (void*, bool) = nullptr;
    int    (*GetProjectStateChangeCount) (void*) = nullptr;
    bool   (*ValidatePtr2) (void*, void*, const char*) = nullptr;
    void*  (*GetMainHwnd) () = nullptr;
    const char* (*GetAppVersion) () = nullptr;
    void   (*UpdateArrange) () = nullptr;
    void   (*PreventUIRefresh) (int) = nullptr;
    void   (*Undo_BeginBlock2) (void*) = nullptr;
    void   (*Undo_EndBlock2) (void*, const char*, int) = nullptr;
    // pistes
    double (*GetMediaTrackInfo_Value) (void*, const char*) = nullptr;
    bool   (*GetSetMediaTrackInfo_String) (void*, const char*, char*, bool) = nullptr;
    int    (*GetTrackNumSends) (void*, int) = nullptr;
    void*  (*GetSetTrackSendInfo) (void*, int, int, const char*, void*) = nullptr;
    double (*GetTrackSendInfo_Value) (void*, int, int, const char*) = nullptr;
    // clips et prises
    int    (*CountTrackMediaItems) (void*) = nullptr;
    void*  (*GetTrackMediaItem) (void*, int) = nullptr;
    int    (*CountSelectedMediaItems) (void*) = nullptr;
    void*  (*GetSelectedMediaItem) (void*, int) = nullptr;
    void*  (*GetMediaItem_Track) (void*) = nullptr;
    double (*GetMediaItemInfo_Value) (void*, const char*) = nullptr;
    bool   (*SetMediaItemInfo_Value) (void*, const char*, double) = nullptr;
    bool   (*GetSetMediaItemInfo_String) (void*, const char*, char*, bool) = nullptr;
    void*  (*SplitMediaItem) (void*, double) = nullptr;
    bool   (*DeleteTrackMediaItem) (void*, void*) = nullptr;
    void*  (*GetActiveTake) (void*) = nullptr;
    int    (*CountTakes) (void*) = nullptr;
    void*  (*GetTake) (void*, int) = nullptr;
    bool   (*TakeIsMIDI) (void*) = nullptr;
    double (*GetMediaItemTakeInfo_Value) (void*, const char*) = nullptr;
    bool   (*GetSetMediaItemTakeInfo_String) (void*, const char*, char*, bool) = nullptr;
    void*  (*GetMediaItemTake_Source) (void*) = nullptr;
    void*  (*GetMediaSourceParent) (void*) = nullptr;
    void   (*GetMediaSourceFileName) (void*, char*, int) = nullptr;
    int    (*GetMediaSourceNumChannels) (void*) = nullptr;
    int    (*GetMediaSourceSampleRate) (void*) = nullptr;
    // lecture du son
    void*  (*CreateTakeAudioAccessor) (void*) = nullptr;
    void*  (*CreateTrackAudioAccessor) (void*) = nullptr;
    void   (*DestroyAudioAccessor) (void*) = nullptr;
    double (*GetAudioAccessorStartTime) (void*) = nullptr;
    int    (*GetAudioAccessorSamples) (void*, int, int, double, int, double*) = nullptr;
    // MIDI
    void*  (*CreateNewMIDIItemInProj) (void*, double, double, const bool*) = nullptr;
    double (*MIDI_GetPPQPosFromProjTime) (void*, double) = nullptr;
    int    (*MIDI_CountEvts) (void*, int*, int*, int*) = nullptr;
    bool   (*MIDI_GetAllEvts) (void*, char*, int*) = nullptr;
    bool   (*MIDI_SetAllEvts) (void*, const char*, int) = nullptr;
    bool   (*MIDI_InsertNote) (void*, bool, bool, double, double, int, int, int, const bool*) = nullptr;
    bool   (*MIDI_InsertCC) (void*, bool, bool, double, int, int, int, int) = nullptr;
    void   (*MIDI_DisableSort) (void*) = nullptr;
    void   (*MIDI_Sort) (void*) = nullptr;
    bool   (*MIDI_GetHash) (void*, bool, char*, int) = nullptr;

    // renvoie le nom de la premiere fonction indispensable qui manque (REAPER trop ancien), nullptr si tout est la
    const char* load (const ReaperBridge& b)
    {
        const char* missing = nullptr;
        auto get = [&] (auto& f, const char* name, bool needed = true)
        {
            f = reinterpret_cast<std::remove_reference_t<decltype (f)>> (b.function (name));
            if (f == nullptr && needed && missing == nullptr) missing = name;
        };
        get (GetPlayStateEx, "GetPlayStateEx"); get (GetPlayPosition2Ex, "GetPlayPosition2Ex");
        get (GetProjectTimeOffset, "GetProjectTimeOffset", false); get (GetProjectStateChangeCount, "GetProjectStateChangeCount", false);
        get (ValidatePtr2, "ValidatePtr2"); get (GetMainHwnd, "GetMainHwnd", false); get (GetAppVersion, "GetAppVersion", false);
        get (UpdateArrange, "UpdateArrange"); get (PreventUIRefresh, "PreventUIRefresh");
        get (Undo_BeginBlock2, "Undo_BeginBlock2"); get (Undo_EndBlock2, "Undo_EndBlock2");
        get (GetMediaTrackInfo_Value, "GetMediaTrackInfo_Value"); get (GetSetMediaTrackInfo_String, "GetSetMediaTrackInfo_String");
        get (GetTrackNumSends, "GetTrackNumSends"); get (GetSetTrackSendInfo, "GetSetTrackSendInfo"); get (GetTrackSendInfo_Value, "GetTrackSendInfo_Value");
        get (CountTrackMediaItems, "CountTrackMediaItems"); get (GetTrackMediaItem, "GetTrackMediaItem");
        get (CountSelectedMediaItems, "CountSelectedMediaItems"); get (GetSelectedMediaItem, "GetSelectedMediaItem"); get (GetMediaItem_Track, "GetMediaItem_Track");
        get (GetMediaItemInfo_Value, "GetMediaItemInfo_Value"); get (SetMediaItemInfo_Value, "SetMediaItemInfo_Value"); get (GetSetMediaItemInfo_String, "GetSetMediaItemInfo_String");
        get (SplitMediaItem, "SplitMediaItem"); get (DeleteTrackMediaItem, "DeleteTrackMediaItem");
        get (GetActiveTake, "GetActiveTake"); get (CountTakes, "CountTakes"); get (GetTake, "GetTake"); get (TakeIsMIDI, "TakeIsMIDI");
        get (GetMediaItemTakeInfo_Value, "GetMediaItemTakeInfo_Value"); get (GetSetMediaItemTakeInfo_String, "GetSetMediaItemTakeInfo_String");
        get (GetMediaItemTake_Source, "GetMediaItemTake_Source"); get (GetMediaSourceParent, "GetMediaSourceParent", false); get (GetMediaSourceFileName, "GetMediaSourceFileName");
        get (GetMediaSourceNumChannels, "GetMediaSourceNumChannels"); get (GetMediaSourceSampleRate, "GetMediaSourceSampleRate");
        get (CreateTakeAudioAccessor, "CreateTakeAudioAccessor"); get (CreateTrackAudioAccessor, "CreateTrackAudioAccessor"); get (DestroyAudioAccessor, "DestroyAudioAccessor");
        get (GetAudioAccessorStartTime, "GetAudioAccessorStartTime"); get (GetAudioAccessorSamples, "GetAudioAccessorSamples");
        get (CreateNewMIDIItemInProj, "CreateNewMIDIItemInProj"); get (MIDI_GetPPQPosFromProjTime, "MIDI_GetPPQPosFromProjTime"); get (MIDI_CountEvts, "MIDI_CountEvts");
        get (MIDI_GetAllEvts, "MIDI_GetAllEvts", false); get (MIDI_SetAllEvts, "MIDI_SetAllEvts", false);
        get (MIDI_InsertNote, "MIDI_InsertNote"); get (MIDI_InsertCC, "MIDI_InsertCC"); get (MIDI_DisableSort, "MIDI_DisableSort", false); get (MIDI_Sort, "MIDI_Sort");
        get (MIDI_GetHash, "MIDI_GetHash", false);
        return missing;
    }
};

// une fenetre modale de REAPER est ouverte (« enregistrer les prises ? », preferences...) : le projet n'est pas touche avant sa fermeture
bool modalOpen (void* mainWindow)
{
   #if JUCE_WINDOWS
    return mainWindow != nullptr && ! IsWindowEnabled (static_cast<HWND> (mainWindow));
   #elif JUCE_MAC
    juce::ignoreUnused (mainWindow);
    auto* app = reinterpret_cast<void* (*) (void*, SEL)> (objc_msgSend) (reinterpret_cast<void*> (objc_getClass ("NSApplication")), sel_registerName ("sharedApplication"));
    return app != nullptr && reinterpret_cast<void* (*) (void*, SEL)> (objc_msgSend) (app, sel_registerName ("modalWindow")) != nullptr;
   #else
    juce::ignoreUnused (mainWindow); return false;
   #endif
}

// petit journal (dossier de reglages d'Omi) : ce qui a ete vu et fait a chaque prise, pour comprendre un souci chez l'utilisateur
void log (const juce::String& line)
{
    const auto f = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile (nhd::folderName()).getChildFile ("Omi").getChildFile ("MidiItems.log");
    f.getParentDirectory().createDirectory();
    if (f.getSize() > 200000) f.replaceWithText (f.loadFileAsString().getLastCharacters (80000).fromFirstOccurrenceOf ("\n", false, false));
    f.appendText (juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H:%M:%S  ") + line + "\n");
}

//==============================================================================
// conversion d'une prise dans son propre thread, au fur et a mesure de sa lecture : la memoire ne garde que quelques minutes de son
class Conversion final : private juce::Thread, private Transcriber::Source
{
public:
    Conversion (int sampleRate, long long samples, const Settings& s) : juce::Thread ("Omi audio to MIDI"), rate (sampleRate), total (samples), set (s)
    {
        blocks.resize ((size_t) (samples / blockSize) + 1);
        started = startThread (juce::Thread::Priority::low);
    }
    ~Conversion() override
    {
        transcriber.cancel = true;
        { const std::lock_guard<std::mutex> l (lock); aborted = true; }
        ready.notify_all();
        stopThread (30000);
    }

    bool running() const          { return started; }
    bool finished() const         { return over.load (std::memory_order_acquire); }
    float progress() const        { return transcriber.progress; }
    Transcription result;         // a lire quand finished()

    // lecture (thread de messages)
    bool room()                   { const std::lock_guard<std::mutex> l (lock); return written - used < (long long) ((Transcriber::learnSeconds + 60.0) * rate); }
    void push (const float* x, int n)
    {
        {
            const std::lock_guard<std::mutex> l (lock);
            for (int i = 0; i < n && written < total;)
            {
                auto& b = blocks[(size_t) (written / blockSize)]; const int at = (int) (written % blockSize), k = std::min (n - i, blockSize - at);
                if (b == nullptr) b = std::make_unique<float[]> ((size_t) blockSize);
                std::copy (x + i, x + i + k, b.get() + at); i += k; written += k;
            }
        }
        ready.notify_one();
    }
    void close()                  { { const std::lock_guard<std::mutex> l (lock); closed = true; } ready.notify_one(); }

private:
    void run() override
    {
        try { result = transcriber.run (static_cast<Transcriber::Source&> (*this), total, (double) rate, set); }
        catch (...) { result = {}; }                    // memoire epuisee : pas de clip, REAPER continue
        over.store (true, std::memory_order_release);
    }

    int read (long long p, float* out, int n) override
    {
        std::unique_lock<std::mutex> l (lock);
        if (p < previous) again = true;                 // second passage : ce qui est derriere ne servira plus
        previous = p;
        if (again) { used = p; for (; (freed + 1) * blockSize <= p; ++freed) blocks[(size_t) freed].reset(); }
        ready.wait (l, [this, p] { return aborted || closed || p < written; });
        if (aborted || p >= written) return 0;
        n = (int) std::min ((long long) n, written - p);
        for (int i = 0; i < n;)
        {
            const auto* b = blocks[(size_t) ((p + i) / blockSize)].get(); const int at = (int) ((p + i) % blockSize), k = std::min (n - i, blockSize - at);
            std::copy (b + at, b + at + k, out + i); i += k;
        }
        return n;
    }

    static constexpr int blockSize = 1 << 16;
    const int rate; const long long total; const Settings set; bool started = false;
    std::mutex lock; std::condition_variable ready;
    std::vector<std::unique_ptr<float[]>> blocks;
    long long written = 0, used = 0, previous = 0, freed = 0; bool closed = false, aborted = false, again = false;
    Transcriber transcriber; std::atomic<bool> over { false };
};
} // namespace

//==============================================================================
struct TakeToMidi::Impl
{
    Impl (TakeToMidi& o, ReaperBridge& b) : owner (o), bridge (b) {}
    ~Impl()
    {
        conversion.reset(); closeAccessor();
        if (owner.recordingHere) showHidden();
    }

    TakeToMidi& owner; ReaperBridge& bridge;
    Api r; bool loaded = false, usable = false;
    void* project = nullptr; void* track = nullptr;
    int ticks = 0; bool inside = false;

    bool ready()
    {
        if (! loaded)
        {
            if (! bridge.available()) return false;
            loaded = true;
            const char* missing = r.load (bridge); usable = missing == nullptr;
            if (missing != nullptr) log ("REAPER " + version() + ": " + missing + " is missing, no MIDI items");
        }
        return usable;
    }
    juce::String version() const { return r.GetAppVersion != nullptr ? juce::String (r.GetAppVersion()) : juce::String ("?"); }

    // ------------------------------------------------------------------ outils
    bool valid (void* p, const char* type) const { return p != nullptr && r.ValidatePtr2 (project, p, type); }
    double itemValue (void* item, const char* name) const { return r.GetMediaItemInfo_Value (item, name); }
    double start (void* item) const { return itemValue (item, "D_POSITION"); }
    double finish (void* item) const { return start (item) + itemValue (item, "D_LENGTH"); }

    juce::String text (void* item, const char* key) const
    {
        char b[2048] = {}; return r.GetSetMediaItemInfo_String (item, key, b, false) ? juce::String::fromUTF8 (b) : juce::String();
    }
    void setText (void* item, const char* key, const juce::String& v) const
    {
        char b[2048] = {}; v.copyToUTF8 (b, sizeof (b)); r.GetSetMediaItemInfo_String (item, key, b, true);
    }
    juce::String guid (void* t) const { char b[128] = {}; r.GetSetMediaTrackInfo_String (t, "GUID", b, false); return juce::String::fromUTF8 (b); }

    std::vector<void*> items (void* t) const
    {
        std::vector<void*> out; const int n = r.CountTrackMediaItems (t);
        for (int i = 0; i < n; ++i) if (auto* item = r.GetTrackMediaItem (t, i)) out.push_back (item);
        return out;
    }
    // couloirs fixes (REAPER 7) : seul le couloir qui joue compte
    bool laneActive (void* t, void* item) const
    {
        const double lane = itemValue (item, "C_LANEPLAYS");
        return (int) r.GetMediaTrackInfo_Value (t, "I_FREEMODE") == 2 ? lane > 0.0 : lane >= 0.0;
    }
    void* audioTake (void* item) const { auto* t = r.GetActiveTake (item); return t != nullptr && ! r.TakeIsMIDI (t) && r.GetMediaItemTake_Source (t) != nullptr ? t : nullptr; }
    void* midiTake (void* item) const  { auto* t = r.GetActiveTake (item); return t != nullptr && r.TakeIsMIDI (t) ? t : nullptr; }
    juce::String fileOf (void* take) const
    {
        auto* source = r.GetMediaItemTake_Source (take); char b[4096] = {};
        for (int depth = 0; source != nullptr && depth < 5; ++depth)
        {
            r.GetMediaSourceFileName (source, b, (int) sizeof (b)); if (b[0] != 0) break;
            source = r.GetMediaSourceParent != nullptr ? r.GetMediaSourceParent (source) : nullptr;                 // section, prise inversee
        }
        return juce::String::fromUTF8 (b);
    }
    std::vector<void*> midiTracks() const
    {
        std::vector<void*> out; for (const auto& t : bridge.receivers()) if (std::find (out.begin(), out.end(), t.track) == out.end()) out.push_back (t.track);
        return out;
    }
    // pistes dont Omi entend le son : la sienne, et celles qui lui envoient leur son
    std::vector<void*> sources() const
    {
        std::vector<void*> out { track }; const int n = r.GetTrackNumSends (track, -1);
        for (int i = 0; i < n; ++i)
            if (r.GetTrackSendInfo_Value (track, -1, i, "I_SRCCHAN") >= 0.0)
                if (auto* t = r.GetSetTrackSendInfo (track, -1, i, "P_SRCTRACK", nullptr)) if (std::find (out.begin(), out.end(), t) == out.end()) out.push_back (t);
        return out;
    }

    // ------------------------------------------------------------------ boucle principale
    void tick()
    {
        if (inside || ! ready()) return;                                                   // jamais imbrique, meme si REAPER ouvre une fenetre pendant un appel
        const juce::ScopedValueSetter<bool> once (inside, true);
        track = bridge.track(); project = bridge.project(); if (track == nullptr) return;
        const bool rec = (r.GetPlayStateEx (project) & 4) != 0, slow = ++ticks % 6 == 0;
        if (rec != wasRecording) { wasRecording = rec; if (rec) recordingStarted(); else recordingStopped(); }
        if (rec) { const double p = r.GetPlayPosition2Ex (project); recordedFrom = std::min (recordedFrom, p); recordedTo = std::max (recordedTo, p); }
        if (slow)
        {
            if (rec) followRecording();
            else if (searching) { if (! modalOpen (r.GetMainHwnd != nullptr ? r.GetMainHwnd() : nullptr)) search (false); }
            else remember();
            refreshCover();
        }
        work();
    }

    // ------------------------------------------------------------------ enregistrement
    bool wasRecording = false, searching = false, hidden = false;
    double recordedFrom = 0.0, recordedTo = 0.0;   // passage enregistre
    std::vector<void*> recordedTracks;             // pistes armees pendant l'enregistrement
    std::set<juce::String> knownFiles; std::set<void*> knownTakes; int knownChange = -1, knownCount = -1, knownTick = 0; bool known = false;

    // prises presentes avant l'enregistrement : le nouveau clip est celui dont le fichier n'est pas dans la liste
    void remember()
    {
        const auto from = sources(); int count = 0; for (auto* t : from) count += r.CountTrackMediaItems (t);
        const int change = r.GetProjectStateChangeCount != nullptr ? r.GetProjectStateChangeCount (project) : -1;
        if (change != -1 && change == knownChange && count == knownCount && ticks - knownTick < 600) return;
        knownChange = change; knownCount = count; knownTick = ticks; known = true;
        knownFiles.clear(); knownTakes.clear();
        for (auto* t : from)
            for (auto* item : items (t))
                for (int k = 0; k < r.CountTakes (item); ++k)
                    if (auto* take = r.GetTake (item, k)) { knownTakes.insert (take); const auto f = fileOf (take); if (f.isNotEmpty()) knownFiles.insert (f); }
    }

    void recordingStarted()
    {
        if (searching) search (true);              // une nouvelle prise commence deja : la precedente d'abord (avec son passage a elle)
        recordedTracks.clear(); recordedFrom = recordedTo = r.GetPlayPosition2Ex (project);
        owner.switches.count = 0; owner.switches.timed = true; ++owner.switches.pass;
        followRecording();
    }

    void followRecording()
    {
        for (auto* t : sources())
            if (r.GetMediaTrackInfo_Value (t, "I_RECARM") > 0.5 && std::find (recordedTracks.begin(), recordedTracks.end(), t) == recordedTracks.end()) recordedTracks.push_back (t);
        if (recordedTracks.empty()) return;
        if (! owner.recordingHere) { owner.recordingHere = true; log ("recording from " + juce::String (recordedFrom, 3) + " s"); }
        // on n'entend que ce qu'on joue : les clips MIDI deja la sont muets le temps de la prise (si Omi est ON)
        const bool wanted = owner.itemsFirst && owner.settings != nullptr && owner.settings().active;
        if (wanted && ! hidden) hideItems(); else if (! wanted && hidden) showHidden();
    }

    void recordingStopped()
    {
        showHidden();
        if (! owner.recordingHere) return;
        owner.recordingHere = false;
        const int n = owner.switches.count.load (std::memory_order_acquire); bool heard = false;
        for (int i = 0; i < n; ++i) heard = heard || owner.switches.at[i].on;
        if (! owner.recordItems || ! heard) { log (owner.recordItems ? "recording stopped, Omi was off" : "recording stopped, MIDI items are off"); return; }
        if (! known) { log ("recording was already running when Omi was loaded"); return; }
        searching = true; emptySearches = 0; lastSeen.clear();
    }

    // clips muets le temps d'une prise : marques, pour retrouver leur etat quoi qu'il arrive (annulation, projet recharge)
    static constexpr const char* hiddenKey = "P_EXT:omi_hidden";
    void hideItems()
    {
        hidden = true; coverChange = -1; int n = 0;
        for (auto* t : midiTracks())
            for (auto* item : items (t))
                if (midiTake (item) != nullptr && itemValue (item, "B_MUTE") < 0.5 && finish (item) > recordedFrom - 0.05)
                {
                    setText (item, hiddenKey, "1"); r.SetMediaItemInfo_Value (item, "B_MUTE", 1.0); ++n;
                    if (start (item) < recordedTo + 0.1) owner.hush = true;                // il jouait peut-etre deja une note
                }
        if (n > 0) { r.UpdateArrange(); log (juce::String (n) + " MIDI item(s) silent while recording"); }
    }
    void showHidden()
    {
        if (! usable || ! hidden) return;
        hidden = false; coverChange = -1; bool any = false;
        for (auto* t : midiTracks()) for (auto* item : items (t)) any = showItem (item) || any;
        if (any) r.UpdateArrange();
    }
    bool showItem (void* item)
    {
        if (itemValue (item, "B_MUTE") < 0.5 || text (item, hiddenKey) != "1") return false;
        r.SetMediaItemInfo_Value (item, "B_MUTE", 0.0); setText (item, hiddenKey, {}); return true;
    }

    // ------------------------------------------------------------------ nouvelle prise
    std::vector<void*> lastSeen; int emptySearches = 0;
    static constexpr int longestSearch = 200;                                          // 20 s apres l'arret (fenetre « enregistrer les prises ? » non comptee)
    void search (bool last)
    {
        std::vector<void*> fresh, playing;
        for (auto* t : recordedTracks)
            if (valid (t, "MediaTrack*"))
                for (auto* item : items (t))
                    if (auto* take = audioTake (item))
                    {
                        const auto f = fileOf (take);
                        if (f.isNotEmpty() ? knownFiles.count (f) != 0 : knownTakes.count (take) != 0) continue;
                        if (finish (item) < recordedFrom - 1.0 || start (item) > recordedTo + 1.0) continue;            // fichier importe ailleurs entre-temps
                        if (last && finish (item) - start (item) < 0.5) continue;                                        // la prise suivante, deja en cours
                        fresh.push_back (item); if (laneActive (t, item)) playing.push_back (item);
                    }
        if (! playing.empty()) fresh = playing;
        if (fresh.empty())
        {
            if (++emptySearches > longestSearch || last) { searching = false; log ("no new audio item on the track"); }        // prise effacee, ou rien d'enregistre
            lastSeen.clear(); return;
        }
        if (fresh != lastSeen && ! last) { lastSeen = fresh; return; }                                              // le clip est stable : on y va
        searching = false; lastSeen.clear();
        std::vector<Switches::At> on; const int n = owner.switches.count.load (std::memory_order_acquire);
        if (owner.switches.timed) for (int i = 0; i < n; ++i) on.push_back (owner.switches.at[i]);
        for (auto* item : fresh)
        {
            enqueue (item, on);
            if (auto* take = audioTake (item)) { knownTakes.insert (take); const auto f = fileOf (take); if (f.isNotEmpty()) knownFiles.insert (f); }
        }
        knownChange = -1;                                                                  // liste refaite au prochain passage hors enregistrement
    }

    // ------------------------------------------------------------------ file de conversion
    struct Job { void* item; void* take; Settings set; std::vector<Switches::At> on; bool viaTrack; };
    struct Done { void* item; void* take; juce::String source; Settings set; Transcription notes; };
    std::deque<Job> jobs; std::vector<Done> results;
    std::unique_ptr<Job> job; std::unique_ptr<Conversion> conversion;
    void* accessor = nullptr; double accessorStart = 0.0, jobLength = 0.0, gain = 1.0, jobStarted = 0.0; int rate = 48000, channels = 1; long long position = 0, total = 0; float loudest = 0.0f;
    std::vector<double> samples; std::vector<float> mono;
    int finishedJobs = 0, unreadable = 0; juce::String message; double messageAt = 0.0;

    void enqueue (void* item, const std::vector<Switches::At>& on)
    {
        auto* take = audioTake (item); if (take == nullptr || owner.settings == nullptr) return;
        auto s = owner.settings(); s.feel = 0; s.active = true;                       // prise entiere : le suivi le plus vif trouve le plus d'attaques, la suite corrige
        jobs.push_back ({ item, take, s, on, false });
    }

    void closeAccessor() { if (accessor != nullptr) { r.DestroyAudioAccessor (accessor); accessor = nullptr; } }
    void endJob()        { conversion.reset(); closeAccessor(); job.reset(); ++finishedJobs; }

    bool startJob()
    {
        auto& j = *job;
        if (! valid (j.item, "MediaItem*") || ! valid (j.take, "MediaItem_Take*")) { log ("item gone before its conversion"); return false; }       // annulation
        auto* source = r.GetMediaItemTake_Source (j.take); if (source == nullptr) { ++unreadable; return false; }
        channels = r.GetMediaSourceNumChannels (source); rate = r.GetMediaSourceSampleRate (source); jobLength = itemValue (j.item, "D_LENGTH");
        if (rate <= 0) rate = 48000;
        while (rate > 50000) rate /= 2;
        if (rate < 32000) rate = 48000;
        if (j.viaTrack)
        {
            auto* t = r.GetMediaItem_Track (j.item);
            accessor = t != nullptr ? r.CreateTrackAudioAccessor (t) : nullptr; accessorStart = start (j.item); gain = 1.0;
            channels = t != nullptr ? (int) r.GetMediaTrackInfo_Value (t, "I_NCHAN") : 2;
        }
        else
        {
            // la prise seule, sans ce qui joue au meme endroit sur la piste ; le volume du clip est applique ici
            accessor = r.CreateTakeAudioAccessor (j.take); if (accessor != nullptr) accessorStart = r.GetAudioAccessorStartTime (accessor);
            gain = itemValue (j.item, "D_VOL") * std::abs (r.GetMediaItemTakeInfo_Value (j.take, "D_VOL"));
        }
        channels = juce::jlimit (1, 128, channels);
        if (accessor == nullptr) { log ("no audio accessor"); ++unreadable; return false; }
        position = 0; total = (long long) (jobLength * rate); loudest = 0.0f; jobStarted = juce::Time::getMillisecondCounterHiRes();
        conversion = std::make_unique<Conversion> (rate, total, j.set);
        if (total <= 0) conversion->close();
        if (! conversion->running()) { log ("no thread for the conversion"); ++unreadable; return false; }
        return true;
    }

    // lecture par petits morceaux dans le thread de messages (l'API l'exige) : quelques millisecondes a chaque passage
    bool readJob()
    {
        auto& j = *job;
        if (! valid (j.item, "MediaItem*") || ! valid (j.take, "MediaItem_Take*") || r.GetActiveTake (j.item) != j.take) { log ("item gone during its conversion"); return false; }
        if (std::abs (itemValue (j.item, "D_LENGTH") - jobLength) > 1.0e-6) { log ("item length changed, conversion restarted"); jobs.push_front (j); --finishedJobs; return false; }
        const double until = juce::Time::getMillisecondCounterHiRes() + 5.0;
        while (position < total && conversion->room() && juce::Time::getMillisecondCounterHiRes() < until)
        {
            const int n = (int) std::min (16384LL, total - position);
            samples.assign ((size_t) (n * channels), 0.0); mono.resize ((size_t) n);
            if (r.GetAudioAccessorSamples (accessor, rate, channels, accessorStart + (double) position / rate, n, samples.data()) < 0)
            {
                log ("audio not readable at " + juce::String ((double) position / rate, 2) + " s" + (j.viaTrack ? " (track)" : ""));
                if (! j.viaTrack) { j.viaTrack = true; jobs.push_front (j); --finishedJobs; } else ++unreadable;
                return false;
            }
            // mono comme en direct : moyenne des deux premieres voies
            for (int i = 0; i < n; ++i)
            {
                const double* s = samples.data() + (size_t) i * (size_t) channels;
                const float v = (float) (gain * (channels > 1 ? 0.5 * (s[0] + s[1]) : s[0])); mono[(size_t) i] = v; loudest = std::max (loudest, std::abs (v));
            }
            conversion->push (mono.data(), n); position += n;
            if (position >= total) conversion->close();
        }
        return true;
    }

    static bool onAt (const std::vector<Switches::At>& on, double t)
    {
        if (on.empty()) return true;
        bool state = on.front().on; for (const auto& s : on) if (s.seconds <= t) state = s.on;
        return state;
    }

    void work()
    {
        if (job == nullptr && ! jobs.empty())
        {
            job = std::make_unique<Job> (std::move (jobs.front())); jobs.pop_front();
            if (! startJob()) endJob();
        }
        else if (job != nullptr)
        {
            if (! readJob()) endJob();
            else if (conversion->finished())
            {
                auto& j = *job; auto& notes = conversion->result; const double at = start (j.item);
                log ("converted " + juce::String (jobLength, 2) + " s in " + juce::String ((juce::Time::getMillisecondCounterHiRes() - jobStarted) / 1000.0, 2) + " s: " + juce::String ((int) notes.notes.size())
                     + " notes, " + juce::String ((int) notes.bends.size()) + " bend points, peak " + juce::String (20.0f * std::log10 (loudest + 1.0e-6f), 1) + " dB" + (j.viaTrack ? " (track)" : ""));
                if (loudest <= 0.0f && ! j.viaTrack) { j.viaTrack = true; jobs.push_front (j); --finishedJobs; }       // silence total : la piste elle-meme
                else
                {
                    // Omi etait OFF (footswitch) : pas de notes a cet endroit
                    auto off = [&] (double t) { return ! onAt (j.on, at + t); };
                    notes.notes.erase (std::remove_if (notes.notes.begin(), notes.notes.end(), [&] (const Transcription::Note& q) { return off (q.start); }), notes.notes.end());
                    notes.bends.erase (std::remove_if (notes.bends.begin(), notes.bends.end(), [&] (const Transcription::Bend& q) { return off (q.time); }), notes.bends.end());
                    auto* t = r.GetMediaItem_Track (j.item);
                    results.push_back ({ j.item, j.take, t != nullptr ? guid (t) : juce::String(), j.set, std::move (notes) });
                }
                endJob();
            }
        }
        // tout est converti : une seule etape d'annulation ; jamais pendant un enregistrement ni derriere une fenetre modale
        if (job == nullptr && jobs.empty() && finishedJobs > 0 && ! wasRecording && ! modalOpen (r.GetMainHwnd != nullptr ? r.GetMainHwnd() : nullptr)) writeResults();
    }

    // ------------------------------------------------------------------ clips MIDI
    static constexpr const char* originKey = "P_EXT:omi_item";                         // clip pose par Omi : piste audio d'origine et empreinte du MIDI
    juce::String fingerprint (void* take) const
    {
        char b[256] = {}; return r.MIDI_GetHash != nullptr && r.MIDI_GetHash (take, false, b, (int) sizeof (b)) ? juce::String::fromUTF8 (b) : juce::String ("?");
    }
    void sign (void* item, const juce::String& source, bool edited) const { if (auto* t = midiTake (item)) setText (item, originKey, source + "|" + (edited ? juce::String ("edited") : fingerprint (t))); }

    void writeResults()
    {
        int notes = 0, made = 0;
        for (const auto& d : results) if (! d.notes.notes.empty()) ++made;
        if (made > 0)
        {
            made = 0;
            r.Undo_BeginBlock2 (project); r.PreventUIRefresh (1);
            auto tracks = midiTracks();
            if (tracks.empty()) if (auto* t = bridge.createMidiTrack()) tracks.push_back (t);
            for (const auto& d : results)
            {
                if (d.notes.notes.empty() || ! valid (d.item, "MediaItem*") || r.GetActiveTake (d.item) != d.take) continue;
                bool ok = false; for (auto* t : tracks) ok = writeItem (t, d) || ok;
                if (ok) { ++made; notes += (int) d.notes.notes.size(); }
            }
            r.PreventUIRefresh (-1); r.UpdateArrange();
            r.Undo_EndBlock2 (project, made > 1 ? "Omi: audio to MIDI items" : "Omi: audio to MIDI item", -1);
            coverChange = -1;
        }
        const juce::String dot (juce::CharPointer_UTF8 (" \xc2\xb7 "));
        if (made > 0)             message = (made > 1 ? juce::String (made) + " MIDI items created" : juce::String ("MIDI item created")) + dot + juce::String (notes) + (notes > 1 ? " notes" : " note");
        else if (unreadable > 0)  message = "Take not readable";
        else if (! results.empty()) message = "No note found in the take";
        messageAt = juce::Time::getMillisecondCounterHiRes();
        log ("REAPER " + version() + ": " + (message.isNotEmpty() ? message : juce::String ("nothing to write")));
        results.clear(); finishedJobs = 0; unreadable = 0;
    }

    bool audioUnder (void* t, double from, double to) const
    {
        for (auto* item : items (t)) if (audioTake (item) != nullptr && finish (item) > from + 0.01 && start (item) < to - 0.01) return true;
        return false;
    }

    // nouvelle prise au meme endroit : le clip d'Omi (meme piste audio) laisse la place ; retouche, il est garde mais muet.
    // Ce qui depasse de la nouvelle prise reste, sauf si l'audio dont il venait a ete supprime
    void makeRoom (void* t, double from, double to, const juce::String& source, void* sourceTrack)
    {
        for (auto* item : items (t))
        {
            const auto mark = text (item, originKey);
            if (mark.isEmpty() || mark.upToFirstOccurrenceOf ("|", false, false) != source || midiTake (item) == nullptr) continue;
            if (finish (item) <= from + 0.001 || start (item) >= to - 0.001) continue;
            const auto print = mark.fromFirstOccurrenceOf ("|", false, false); const bool edited = print == "?" || print != fingerprint (midiTake (item));
            auto keep = [&] (void* part) { if (edited || sourceTrack == nullptr || audioUnder (sourceTrack, start (part), finish (part))) sign (part, source, edited); else r.DeleteTrackMediaItem (t, part); };
            auto* middle = item;
            if (start (item) < from - 0.001) { middle = r.SplitMediaItem (item, from); keep (item); if (middle == nullptr) continue; }
            if (finish (middle) > to + 0.001) if (auto* right = r.SplitMediaItem (middle, to)) keep (right);
            if (edited) { sign (middle, source, true); setText (middle, hiddenKey, {}); r.SetMediaItemInfo_Value (middle, "B_MUTE", 1.0); }
            else r.DeleteTrackMediaItem (t, middle);
        }
    }

    struct Midi { long long tick; int order; unsigned char bytes[3]; char flag; };
    bool writeItem (void* t, const Done& d)
    {
        const double from = start (d.item), to = finish (d.item);
        makeRoom (t, from, to, d.source, r.GetMediaItem_Track (d.item));
        auto* item = r.CreateNewMIDIItemInProj (t, from, to, nullptr); auto* take = item != nullptr ? r.GetActiveTake (item) : nullptr;
        if (take == nullptr) { log ("the MIDI item could not be created"); return false; }

        // evenements en tics du clip (la carte de tempo est suivie par REAPER)
        std::vector<Midi> ev; const auto chan = (unsigned char) juce::jlimit (0, 15, d.set.channel - 1);
        auto tick = [&] (double seconds) { return std::max (0LL, (long long) std::llround (r.MIDI_GetPPQPosFromProjTime (take, from + seconds))); };
        const long long end = std::max (1LL, tick (to - from));
        if (d.set.bendRange > 0)
        {
            // plage du pitch bend (RPN 0), puis les points de pitch bend : droite jusqu'au point suivant, ou palier
            const unsigned char rpn[6][2] = { { 101, 0 }, { 100, 0 }, { 6, (unsigned char) d.set.bendRange }, { 38, 0 }, { 101, 127 }, { 100, 127 } };
            for (int i = 0; i < 6; ++i) ev.push_back ({ i, 1, { (unsigned char) (0xb0 | chan), rpn[i][0], rpn[i][1] }, 0 });
            long long previous = 5;
            auto bend = [&] (long long at, float semis, bool ramp)
            {
                const int v = juce::jlimit (0, 16383, 8192 + juce::roundToInt (semis / (float) d.set.bendRange * 8191.0f)); previous = std::max (at, previous + 1);
                ev.push_back ({ previous, 2, { (unsigned char) (0xe0 | chan), (unsigned char) (v & 127), (unsigned char) (v >> 7) }, (char) (ramp ? 16 : 0) });
            };
            bend (6, 0.0f, false);
            for (const auto& b : d.notes.bends) bend (tick (b.time), b.semis, b.ramp);
        }
        for (const auto& q : d.notes.notes)
        {
            const long long a = std::min (tick (q.start), end - 1), b = juce::jlimit (a + 1, end, tick (q.end));
            ev.push_back ({ a, 3, { (unsigned char) (0x90 | chan), (unsigned char) q.pitch, (unsigned char) q.velocity }, 0 });
            ev.push_back ({ b, 0, { (unsigned char) (0x80 | chan), (unsigned char) q.pitch, 0 }, 0 });
        }
        ev.erase (std::remove_if (ev.begin(), ev.end(), [end] (const Midi& m) { return m.tick > end; }), ev.end());
        std::stable_sort (ev.begin(), ev.end(), [] (const Midi& a, const Midi& b) { return a.tick != b.tick ? a.tick < b.tick : a.order < b.order; });

        const int expected = (int) d.notes.notes.size();
        if (! writeAtOnce (take, ev, end, expected) && ! writeOneByOne (take, d, tick, end, ev, expected)) log ("the notes could not be written");

        juce::String name ("Omi"); char b[4096] = {};
        if (r.GetSetMediaItemTakeInfo_String (d.take, "P_NAME", b, false) && b[0] != 0) name << " - " << juce::String::fromUTF8 (b).upToLastOccurrenceOf (".wav", false, true);
        name.copyToUTF8 (b, sizeof (b)); r.GetSetMediaItemTakeInfo_String (take, "P_NAME", b, true);
        r.SetMediaItemInfo_Value (item, "B_LOOPSRC", 0.0);                                  // clip allonge : du silence, pas les notes en boucle
        sign (item, d.source, false);
        return true;
    }

    int noteCount (void* take) const { int n = 0, cc = 0, other = 0; r.MIDI_CountEvts (take, &n, &cc, &other); return n; }

    // tout le MIDI d'un coup (format de MIDI_SetAllEvts : ecart en tics, drapeaux, taille, octets) ; le dernier evenement marque la fin du clip
    bool writeAtOnce (void* take, const std::vector<Midi>& ev, long long end, int expected) const
    {
        if (r.MIDI_GetAllEvts == nullptr || r.MIDI_SetAllEvts == nullptr) return false;
        std::vector<char> old (4096, 0), out; int size = (int) old.size();
        const bool read = r.MIDI_GetAllEvts (take, old.data(), &size); size = juce::jlimit (0, (int) old.size(), size);
        long long last = 0; for (int p = 0; read && p + 9 <= size;) { int offset = 0, len = 0; std::memcpy (&offset, old.data() + p, 4); std::memcpy (&len, old.data() + p + 5, 4); if (len < 0) break; last += offset; p += 9 + len; }
        if (last > 0) end = last;                                                           // fin exacte donnee par REAPER
        long long now = 0;
        auto put = [&] (long long tick, char flag, const unsigned char* bytes)
        {
            tick = juce::jlimit (now, end, tick);
            const int offset = (int) (tick - now), len = 3; const size_t p = out.size(); out.resize (p + 12); now = tick;
            std::memcpy (out.data() + p, &offset, 4); out[p + 4] = flag; std::memcpy (out.data() + p + 5, &len, 4); std::memcpy (out.data() + p + 9, bytes, 3);
        };
        for (const auto& m : ev) put (m.tick, m.flag, m.bytes);
        const unsigned char off[3] = { 0xb0, 0x7b, 0x00 }; put (end, 0, off);
        if (r.MIDI_SetAllEvts (take, out.data(), (int) out.size()) && noteCount (take) == expected) return true;
        log ("MIDI_SetAllEvts: " + juce::String (noteCount (take)) + " notes instead of " + juce::String (expected));
        if (read) r.MIDI_SetAllEvts (take, old.data(), size);
        return false;
    }

    // secours : note par note ; les droites du pitch bend deviennent des marches de 10 ms
    template <typename Tick>
    bool writeOneByOne (void* take, const Done& d, Tick&& tick, long long end, const std::vector<Midi>& ev, int expected) const
    {
        const bool noSort = true; const int chan = juce::jlimit (0, 15, d.set.channel - 1);
        if (r.MIDI_DisableSort != nullptr) r.MIDI_DisableSort (take);
        for (const auto& q : d.notes.notes)
        {
            const long long a = std::min (tick (q.start), end - 1);
            r.MIDI_InsertNote (take, false, false, (double) a, (double) juce::jlimit (a + 1, end, tick (q.end)), chan, q.pitch, q.velocity, &noSort);
        }
        for (const auto& m : ev) if (m.order == 1) r.MIDI_InsertCC (take, false, false, (double) m.tick, m.bytes[0] & 0xf0, chan, m.bytes[1], m.bytes[2]);
        for (size_t i = 0; i < d.notes.bends.size(); ++i)
        {
            const auto& a = d.notes.bends[i]; const double stop = a.ramp && i + 1 < d.notes.bends.size() ? d.notes.bends[i + 1].time : a.time;
            for (double s = a.time; s <= stop; s += 0.010)
            {
                const float z = stop > a.time ? a.semis + (d.notes.bends[i + 1].semis - a.semis) * (float) ((s - a.time) / (stop - a.time)) : a.semis;
                const int v = juce::jlimit (0, 16383, 8192 + juce::roundToInt (z / (float) std::max (1, d.set.bendRange) * 8191.0f));
                r.MIDI_InsertCC (take, false, false, (double) std::min (end, tick (s)), 0xe0, chan, v & 127, v >> 7);
            }
        }
        r.MIDI_Sort (take);
        return noteCount (take) == expected;
    }

    // ------------------------------------------------------------------ positions couvertes par un clip MIDI (le MIDI en direct s'y tait)
    int coverChange = -1, coverTick = 0;
    void refreshCover()
    {
        // depart du projet decale (« project start time ») : le temps donne aux plugins peut en tenir compte ou non
        const double host = owner.hostSeconds.load (std::memory_order_relaxed), offset = r.GetProjectTimeOffset != nullptr ? r.GetProjectTimeOffset (project, false) : 0.0;
        if ((r.GetPlayStateEx (project) & 1) != 0 && host > -1.0e8)
        {
            const double p = r.GetPlayPosition2Ex (project);
            owner.cover.shift.store (std::abs (offset) > 0.01 && std::abs (host - p - offset) < std::abs (host - p) ? offset : 0.0, std::memory_order_relaxed);
        }
        const int change = r.GetProjectStateChangeCount != nullptr ? r.GetProjectStateChangeCount (project) : -1;
        if (change != -1 && change == coverChange && ticks - coverTick < 90) return;
        coverChange = change; coverTick = ticks;
        std::vector<std::pair<double, double>> c;
        for (auto* t : midiTracks())
            for (auto* item : items (t))
            {
                if (! wasRecording) showItem (item);                                       // reste muet apres une prise annulee : remis en etat
                auto* take = midiTake (item); if (take == nullptr || itemValue (item, "B_MUTE") > 0.5 || ! laneActive (t, item)) continue;
                if (noteCount (take) > 0) c.push_back ({ start (item), finish (item) });
            }
        std::sort (c.begin(), c.end());
        size_t n = 0; for (const auto& i : c) { if (n > 0 && i.first <= c[n - 1].second + 0.005) c[n - 1].second = std::max (c[n - 1].second, i.second); else c[n++] = i; }
        c.resize (std::min (n, (size_t) Cover::most));
        auto& o = owner.cover; const unsigned s = o.stamp.load (std::memory_order_relaxed);
        o.stamp.store (s + 1, std::memory_order_relaxed); std::atomic_thread_fence (std::memory_order_release);
        for (size_t i = 0; i < c.size(); ++i) { o.from[i].store (c[i].first, std::memory_order_relaxed); o.to[i].store (c[i].second, std::memory_order_relaxed); }
        o.count.store ((int) c.size(), std::memory_order_relaxed);
        o.stamp.store (s + 2, std::memory_order_release);
    }
};

//==============================================================================
TakeToMidi::TakeToMidi (ReaperBridge& b) : impl (std::make_unique<Impl> (*this, b)) {}
TakeToMidi::~TakeToMidi() { impl.reset(); }

void TakeToMidi::tick()            { impl->tick(); }
bool TakeToMidi::available() const { return impl->ready(); }

int TakeToMidi::audioItems (bool wholeTrack) const
{
    auto& m = *impl; if (! m.ready()) return 0;
    int n = 0;
    if (wholeTrack) { for (auto* item : m.items (m.bridge.track())) n += m.audioTake (item) != nullptr ? 1 : 0; }
    else            { for (int i = 0; i < m.r.CountSelectedMediaItems (m.bridge.project()); ++i) if (auto* item = m.r.GetSelectedMediaItem (m.bridge.project(), i)) n += m.audioTake (item) != nullptr ? 1 : 0; }
    return n;
}

int TakeToMidi::convert (bool wholeTrack)
{
    auto& m = *impl; if (! m.ready()) return 0;
    std::vector<void*> list;
    if (wholeTrack) { for (auto* item : m.items (m.bridge.track())) if (m.laneActive (m.bridge.track(), item)) list.push_back (item); }
    else            { for (int i = 0; i < m.r.CountSelectedMediaItems (m.bridge.project()); ++i) if (auto* item = m.r.GetSelectedMediaItem (m.bridge.project(), i)) list.push_back (item); }
    const size_t before = m.jobs.size(); for (auto* item : list) m.enqueue (item, {});
    const int n = (int) (m.jobs.size() - before); log ("conversion of " + juce::String (n) + (wholeTrack ? " item(s), whole track" : " selected item(s)"));
    return n;
}

void TakeToMidi::cancel()
{
    auto& m = *impl; if (percent() < 0) return;
    m.jobs.clear(); if (m.job != nullptr) m.endJob();
    m.results.clear(); m.finishedJobs = 0; m.unreadable = 0; m.message = "Conversion stopped"; m.messageAt = juce::Time::getMillisecondCounterHiRes(); log ("conversion stopped");
}

bool TakeToMidi::recording() const { return recordingHere && recordItems; }

int TakeToMidi::percent() const
{
    const auto& m = *impl; if (m.job == nullptr && m.jobs.empty()) return -1;
    const float now = m.conversion != nullptr ? m.conversion->progress() : 0.0f;
    return juce::jlimit (0, 99, (int) (100.0f * ((float) m.finishedJobs + now) / (float) std::max (1, m.finishedJobs + (m.job != nullptr ? 1 : 0) + (int) m.jobs.size())));
}

juce::String TakeToMidi::takeMessage()
{
    const auto m = std::exchange (impl->message, juce::String());
    return juce::Time::getMillisecondCounterHiRes() - impl->messageAt < 10000.0 ? m : juce::String();       // fenetre fermee entre-temps : message perime
}

//==============================================================================
// thread audio
bool TakeToMidi::itemPlays (double seconds) const noexcept
{
    hostSeconds.store (seconds, std::memory_order_relaxed);
    if (recordingHere.load (std::memory_order_relaxed) || ! itemsFirst.load (std::memory_order_relaxed)) return false;
    const double t = seconds - cover.shift.load (std::memory_order_relaxed) + 0.002;
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        const unsigned s = cover.stamp.load (std::memory_order_acquire); if ((s & 1) != 0) continue;
        const int n = std::min (cover.count.load (std::memory_order_relaxed), (int) Cover::most); bool in = false;
        for (int i = 0; i < n && ! in; ++i) in = t >= cover.from[i].load (std::memory_order_relaxed) && t < cover.to[i].load (std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_acquire);
        if (cover.stamp.load (std::memory_order_relaxed) == s) { lastPlays.store (in, std::memory_order_relaxed); return in; }
    }
    return lastPlays.load (std::memory_order_relaxed);          // liste en cours d'ecriture : comme au bloc precedent
}

void TakeToMidi::heard (bool on, bool timeKnown, double seconds) noexcept
{
    auto& w = switches;
    if (! recordingHere.load (std::memory_order_relaxed)) { w.writing = -1; return; }
    const int p = w.pass.load (std::memory_order_acquire); const bool first = p != w.writing; int n = first ? 0 : w.count.load (std::memory_order_relaxed);
    if (! first && on == w.last) return;
    if (! timeKnown || (n > 0 && seconds < w.at[n - 1].seconds)) w.timed.store (false, std::memory_order_relaxed);         // temps inconnu, ou enregistrement en boucle
    if (n < Switches::most) { w.at[n] = { seconds, on }; w.count.store (n + 1, std::memory_order_release); }
    w.writing = p; w.last = on;
}
} // namespace omi
