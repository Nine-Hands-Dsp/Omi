#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <atomic>
#include <functional>
#include <utility>
#include <vector>
#include "NineHandsFolder.h"
#include "NineHandsSettings.h"
#include "NineHandsMenu.h"

//==============================================================================
// NINE HANDS | DSP (fichier commun, dec. 2026) : presets utilisateur de toutes les pedales, dans un dossier au choix.
//  - un fichier par preset, <nom>.<pedale> (ex. « Deep Hall.holyverb »), sous-dossiers compris (deux niveaux) ;
//  - dossier : celui choisi pour la pedale, sinon <dossier commun>\<Pedale> s'il a ete choisi pour toutes les pedales,
//    sinon Documents\Nine Hands DSP\<Pedale>\Presets. Quand il change, les presets existants y sont copies s'il n'en contient
//    encore aucun (l'ancien dossier n'est jamais modifie) ;
//  - la barre de presets affiche toujours le nom du dernier preset charge, suivi de « * » apres un reglage.
// Processeur : un membre Library (lecture et ecriture des reglages fournies par la pedale), store() / restore() dans l'etat,
//              noteFactory (i) a chaque preset usine charge.
// Editeur    : un membre Menus : add() dans les menus, handle() dans leur retour, step() pour les fleches.
//==============================================================================
namespace NineHandsPresets
{
    using namespace juce;

    // « currentPreset » de la pedale : 0.. = preset usine ; et :
    constexpr int userIndex = 100;       // preset du dossier (son nom est dans la Library)
    constexpr int editedIndex = -1;      // un reglage a bouge depuis le chargement
    constexpr int defaultIndex = -2;     // reglages de depart d'une nouvelle instance (pedales qui ne partent pas d'un preset usine)

    struct Entry
    {
        File file; String name, group;   // group = sous-dossier (« » = le dossier lui-meme)
        String id() const { return group.isEmpty() ? name : group + "/" + name; }
    };

    class Library
    {
    public:
        using Write  = std::function<void (XmlElement&)>;         // reglages en cours -> attributs du preset
        using Read   = std::function<void (const XmlElement&)>;   // attributs du preset -> reglages
        using Chosen = std::function<void()>;                     // preset du dossier charge ou enregistre : currentPreset = userIndex
        using Legacy = std::function<void (Library&)>;            // anciens emplacements « User 1-9 » : importSlots / importPreset

        Library (const String& pluginName, Write w, Read r, Chosen c, Legacy l = {})
            : plugin (pluginName), ext (pluginName.toLowerCase().retainCharacters ("abcdefghijklmnopqrstuvwxyz0123456789")),
              write (std::move (w)), read (std::move (r)), chosen (std::move (c)), legacy (std::move (l)), scanner (*this) {}
        ~Library() { scanner.stopThread (-1); }

        //---------------------------------------------------------------- preset en cours
        void noteFactory (int index) { base = index; }
        void noteUser (const String& id) { { const ScopedLock sl (lock); userId = id; } base = userIndex; }
        int lastLoaded() const { return base.load(); }              // comme currentPreset ; -1 = inconnu (ancien projet)
        String user() const { const ScopedLock sl (lock); return userId; }
        String userName() const { return user().fromLastOccurrenceOf ("/", false, false); }

        // texte de la barre : nom du dernier preset charge, suivi de « * » si un reglage a bouge depuis ; jamais vide
        template <typename FactoryLine>
        String line (int current, int numFactory, FactoryLine&& factoryLine) const
        {
            const int c = current == editedIndex ? base.load() : current;
            const String s = c >= userIndex ? userName() : c >= 0 && c < numFactory ? String (factoryLine (c)) : c == defaultIndex ? String ("Default") : String();
            if (s.isEmpty()) return "Edited";
            return current == editedIndex ? s + " *" : s;
        }

        // etat du projet : a ecrire apres currentPreset ; restore() renvoie currentPreset (anciens projets : 101 a 109 = « User 1 » a « User 9 »)
        template <typename State> void store (State& s) const { put (s, "userPreset", user()); put (s, "basePreset", String (base.load())); }
        template <typename State> int restore (const State& s, int current)
        {
            const String b = got (s, "basePreset");
            const int was = b.isNotEmpty() ? b.getIntValue() : current;
            { const ScopedLock sl (lock); userId = got (s, "userPreset"); if (userId.isEmpty() && was > userIndex) userId = "User " + String (was - userIndex); }
            base = jmin (was, userIndex);
            return jmin (current, userIndex);
        }
        // projets d'avant les dossiers de presets, ou seul le nom du preset etait enregistre (« » = regle a la main)
        template <typename State, typename FactoryName>
        int restoreNamed (State& s, const String& name, int numFactory, FactoryName&& factoryName)
        {
            if (got (s, "basePreset").isNotEmpty()) return restore (s, got (s, "currentPreset").getIntValue());
            int c = name.isEmpty() ? editedIndex : userIndex;
            for (int i = 0; i < numFactory; ++i) if (name == String (factoryName (i))) c = i;
            if (c == userIndex) put (s, "userPreset", name);
            return restore (s, c);
        }

        //---------------------------------------------------------------- dossier
        String extension() const { return ext; }
        String pluginName() const { return plugin; }
        File settingsFile() const { return appData().getChildFile (plugin).getChildFile ("settings.xml"); }
        static File commonFile() { return appData().getChildFile ("presets.xml"); }
        File defaultFolder() const { return File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("Nine Hands DSP").getChildFile (plugin).getChildFile ("Presets"); }
        File folder() const
        {
            const auto own = NineHandsSettings::getString (settingsFile(), "presetFolder");
            if (own.isNotEmpty() && File::isAbsolutePath (own)) return File (own);
            const auto all = NineHandsSettings::getString (commonFile(), "presetRoot");
            if (all.isNotEmpty() && File::isAbsolutePath (all)) return File (all).getChildFile (plugin);
            return defaultFolder();
        }
        void setFolder (const File& dir)      { NineHandsSettings::setString (settingsFile(), "presetFolder", dir == defaultFolder() ? String() : dir.getFullPathName()); }
        void setCommonRoot (const File& root) { NineHandsSettings::setString (commonFile(), "presetRoot", root.getFullPathName()); NineHandsSettings::setString (settingsFile(), "presetFolder", {}); }
        void useDefaultFolder()               { setFolder (defaultFolder()); if (folder() != defaultFolder()) NineHandsSettings::setString (settingsFile(), "presetFolder", defaultFolder().getFullPathName()); }

        // relit le dossier en arriere-plan (un dossier reseau absent ne bloque jamais la fenetre) ; attend au plus waitMs
        void refresh (int waitMs)
        {
            const auto dir = folder();
            for (int pass = 0; pass < 2; ++pass)
            {
                if (! scanner.isThreadRunning()) { scanner.dir = dir; scanner.startThread(); }
                if (waitMs > 0) scanner.waitForThreadToExit (waitMs);
                if (scanner.isThreadRunning()) return;                       // pas fini : la liste connue reste affichee
                if (scanner.fresh) { entries.swap (scanner.found); scanner.fresh = false; copied += scanner.copied; reachable = scanner.reachable; }
                if (scanner.dir == dir) return;
            }
        }
        const std::vector<Entry>& list() const { return entries; }
        int indexOf (const String& id) const { for (int i = 0; i < (int) entries.size(); ++i) if (entries[(size_t) i].id().equalsIgnoreCase (id)) return i; return -1; }
        int indexOfCurrent() const { return indexOf (user()); }
        bool available() const { return reachable; }                         // faux : dossier choisi introuvable (disque ou reseau absent)
        int takeCopied() { return std::exchange (copied, 0); }              // presets copies dans le nouveau dossier

        //---------------------------------------------------------------- enregistrer / charger
        File withExtension (const File& f) const { return f.getFileName().endsWithIgnoreCase ("." + ext) ? f : f.getSiblingFile (f.getFileName() + "." + ext); }
        bool save (const File& where)
        {
            const auto f = withExtension (where);
            XmlElement x ("NineHandsPreset");
            write (x);
            if (! writeFile (x, f)) return false;
            noteUser (idOf (f, folder()));
            chosen();
            return true;
        }
        bool load (const File& f)
        {
            const auto x = XmlDocument::parse (f);
            if (x == nullptr || (x->hasAttribute ("plugin") && ! x->getStringAttribute ("plugin").equalsIgnoreCase (plugin))) return false;
            read (*x);
            noteUser (idOf (f, folder()));
            chosen();
            return true;
        }

        //---------------------------------------------------------------- anciens emplacements « User 1-9 », repris une seule fois en fichiers
        void prepare()
        {
            if (NineHandsSettings::getString (settingsFile(), "slotsImported") == "1") return;
            if (legacy) legacy (*this);
            NineHandsSettings::setString (settingsFile(), "slotsImported", "1");
        }
        // un fichier XML avec un element par emplacement : attributs slot, name (facultatif) et reglages
        void importSlots (const File& xml)
        {
            const auto root = xml.existsAsFile() ? XmlDocument::parse (xml) : nullptr;
            if (root == nullptr) return;
            for (auto* e : root->getChildIterator())
                if (e->hasAttribute ("slot")) importPreset (e->getStringAttribute ("name", "User " + e->getStringAttribute ("slot")), *e);
        }
        void importPreset (const String& name, const XmlElement& from)
        {
            XmlElement x (from);
            x.setTagName ("NineHandsPreset");
            x.removeAttribute ("slot");
            const auto base = File::createLegalFileName (name.trim()).trim();
            for (int n = 1; n < 100; ++n)                                    // deux presets du meme nom : « Nom » et « Nom (2) »
            {
                const auto f = folder().getChildFile ((base.isEmpty() ? "Preset" : base) + (n > 1 ? " (" + String (n) + ")" : String()) + "." + ext);
                if (! f.existsAsFile()) { writeFile (x, f); return; }
                x.setAttribute ("plugin", plugin); x.setAttribute ("name", nameOf (f));
                const auto old = XmlDocument::parse (f);
                if (old != nullptr && old->isEquivalentTo (&x, true)) return;       // deja repris
            }
        }
        static File appData() { return File::getSpecialLocation (File::userApplicationDataDirectory).getChildFile (nhd::folderName()); }

    private:
        static void put (ValueTree& s, const char* key, const String& v)  { s.setProperty (key, v, nullptr); }
        static void put (XmlElement& s, const char* key, const String& v) { s.setAttribute (key, v); }
        static String got (const ValueTree& s, const char* key)  { return s.getProperty (key).toString(); }
        static String got (const XmlElement& s, const char* key) { return s.getStringAttribute (key); }

        String nameOf (const File& f) const { return f.getFileName().dropLastCharacters (ext.length() + 1); }
        String idOf (const File& f, const File& dir) const
        {
            const auto p = f.getParentDirectory();
            return (p != dir && f.isAChildOf (dir) ? p.getRelativePathFrom (dir).replaceCharacter ('\\', '/') + "/" : String()) + nameOf (f);
        }
        bool writeFile (XmlElement& x, const File& f) const
        {
            x.setAttribute ("plugin", plugin);
            x.setAttribute ("name", nameOf (f));
            return f.getParentDirectory().createDirectory().wasOk() && x.writeTo (f);
        }

        struct Scanner : public Thread
        {
            explicit Scanner (Library& l) : Thread ("NINE HANDS presets"), lib (l) {}
            void run() override
            {
                copied = 0;
                // le dossier a change : les presets de l'ancien y sont copies s'il n'en contient encore aucun
                const auto file = lib.settingsFile();
                const auto before = NineHandsSettings::getString (file, "presetFolderUsed");
                const File old = before.isNotEmpty() && File::isAbsolutePath (before) ? File (before) : lib.defaultFolder();
                found = look (dir);
                if (old != dir && found.empty() && ! threadShouldExit())
                {
                    for (const auto& e : look (old))
                    {
                        const auto to = dir.getChildFile (e.group).getChildFile (e.file.getFileName());
                        if (to.getParentDirectory().createDirectory().wasOk() && ! to.exists() && e.file.copyFileTo (to)) ++copied;
                    }
                    if (copied > 0) found = look (dir);
                }
                reachable = dir.isDirectory() || dir == lib.defaultFolder() || dir.getParentDirectory().isDirectory();
                if (before != dir.getFullPathName() && reachable) NineHandsSettings::setString (file, "presetFolderUsed", dir.getFullPathName());
                fresh = true;
            }
            std::vector<Entry> look (const File& root)
            {
                std::vector<Entry> v;
                collect (v, root, {}, 0);
                std::sort (v.begin(), v.end(), [] (const Entry& a, const Entry& b)
                {
                    const int g = a.group.compareNatural (b.group);
                    return g != 0 ? g < 0 : a.name.compareNatural (b.name) < 0;
                });
                return v;
            }
            void collect (std::vector<Entry>& v, const File& d, const String& group, int depth)
            {
                if (threadShouldExit() || ! d.isDirectory()) return;
                for (const auto& f : d.findChildFiles (File::findFiles, false, "*." + lib.ext))
                    if (v.size() < 5000 && f.getFileName().endsWithIgnoreCase ("." + lib.ext)) v.push_back ({ f, lib.nameOf (f), group });
                if (depth >= 2) return;
                for (const auto& sub : d.findChildFiles (File::findDirectories | File::ignoreHiddenFiles, false))
                    collect (v, sub, group.isEmpty() ? sub.getFileName() : group + "/" + sub.getFileName(), depth + 1);
            }
            Library& lib;
            File dir;
            std::vector<Entry> found;
            std::atomic<bool> fresh { false };
            bool reachable = true;
            int copied = 0;
        };

        const String plugin, ext;
        Write write; Read read; Chosen chosen; Legacy legacy;
        CriticalSection lock;
        String userId;
        std::atomic<int> base { 0 };
        std::vector<Entry> entries;
        bool reachable = true;
        int copied = 0;
        Scanner scanner;                     // en dernier : son thread s'arrete avant le reste
    };

    //==========================================================================
    // preset = tous les parametres du plugin, sauf ceux de « skip » (bypass, sens de la pedale, reponse MIDI...)
    inline void writeParameters (const AudioProcessor& p, XmlElement& x, const StringArray& skip)
    {
        for (auto* prm : p.getParameters())
            if (auto* rp = dynamic_cast<RangedAudioParameter*> (prm))
                if (! skip.contains (rp->getParameterID())) x.setAttribute (rp->getParameterID(), (double) rp->convertFrom0to1 (rp->getValue()));
    }
    // thread de messages (previent l'hote)
    inline void readParameters (AudioProcessor& p, const XmlElement& x, const StringArray& skip)
    {
        for (auto* prm : p.getParameters())
            if (auto* rp = dynamic_cast<RangedAudioParameter*> (prm))
                if (x.hasAttribute (rp->getParameterID()) && ! skip.contains (rp->getParameterID()))
                {
                    rp->beginChangeGesture();
                    rp->setValueNotifyingHost (rp->convertTo0to1 ((float) x.getDoubleAttribute (rp->getParameterID())));
                    rp->endChangeGesture();
                }
    }

    //==========================================================================
    class Menus
    {
    public:
        using Say = std::function<void (const String&)>;             // message bref a la place du nom du preset

        Menus (Library& l, Component& editor, Say s) : lib (l), owner (&editor), say (std::move (s)) { lib.prepare(); lib.refresh (0); }

        enum { idLoadFrom = 7101, idSaveNew, idFolder, idFolderAll, idOpenFolder, idFolderDefault, idLoad = 100000, idSave = 200000, idDelete = 300000 };

        // « Load user preset », « Save user preset » et « Preset folder » ; current = currentPreset de la pedale
        void add (PopupMenu& m, int current)
        {
            lib.refresh (250);
            shown = lib.list();
            const int cur = current >= userIndex ? lib.indexOfCurrent() : -1;
            PopupMenu load, save, dir;
            if (shown.empty()) NineHandsMenu::addItem (load, 7199, lib.available() ? "No preset in the folder yet" : "Folder not available", NineHandsMenu::icoDot, false);
            fill (load, idLoad, cur, {});
            load.addSeparator();
            NineHandsMenu::addItem (load, idLoadFrom, "Load From File...", NineHandsMenu::icoLoad);
            fillSave (save, cur);
            const auto path = lib.folder().getFullPathName();
            NineHandsMenu::addItem (dir, 7198, path.length() > 58 ? path.substring (0, 14) + "..." + path.getLastCharacters (41) : path, NineHandsMenu::icoDot, false);
            dir.addSeparator();
            NineHandsMenu::addItem (dir, idFolder, "Choose Folder...", NineHandsMenu::icoFolder);
            NineHandsMenu::addItem (dir, idFolderAll, "One Folder For All Pedals...", NineHandsMenu::icoPedal);
            NineHandsMenu::addItem (dir, idOpenFolder, "Open Folder", NineHandsMenu::icoLoad);
            NineHandsMenu::addItem (dir, idFolderDefault, "Back To Default Folder", NineHandsMenu::icoClear, lib.folder() != lib.defaultFolder());
            PopupMenu del;
            fill (del, idDelete, -1, {});
            dir.addSeparator();
            NineHandsMenu::addSubMenu (dir, "Delete A Preset", del, NineHandsMenu::icoClear, ! shown.empty());
            NineHandsMenu::addSubMenu (m, "Load User Preset", load, NineHandsMenu::icoLoad);
            NineHandsMenu::addSubMenu (m, "Save User Preset", save, NineHandsMenu::icoSave);
            NineHandsMenu::addSubMenu (m, "Preset Folder", dir, NineHandsMenu::icoFolder);
        }

        // menu d'un bouton d'enregistrement : « New preset... » et les presets du dossier
        void addSave (PopupMenu& m, int current)
        {
            lib.refresh (250);
            shown = lib.list();
            fillSave (m, current >= userIndex ? lib.indexOfCurrent() : -1);
        }

        // la meme liste pour un autre usage (ex. un preset par footswitch) : identifiants firstId + i, a relire avec shownEntry (i) ;
        // reload = false quand add() vient deja de remplir ce menu
        void addList (PopupMenu& m, int firstId, int current, bool reload)
        {
            if (reload) { lib.refresh (250); shown = lib.list(); }
            fill (m, firstId, current, {});
        }
        const Entry* shownEntry (int i) const { return isPositiveAndBelow (i, (int) shown.size()) ? &shown[(size_t) i] : nullptr; }

        // retour d'un menu : vrai si le choix concerne les presets du dossier (a tester avant les autres identifiants)
        bool handle (int r)
        {
            if (r >= idDelete)    { if (r - idDelete < (int) shown.size()) askDelete (shown[(size_t) (r - idDelete)]); return true; }
            if (r >= idSave)      { if (r - idSave < (int) shown.size()) saveTo (shown[(size_t) (r - idSave)].file); return true; }
            if (r >= idLoad)      { if (r - idLoad < (int) shown.size()) loadFrom (shown[(size_t) (r - idLoad)].file); return true; }
            if (r < idLoadFrom || r > 7199) return false;
            const auto dir = lib.folder();
            const auto start = dir.isDirectory() ? dir : File::getSpecialLocation (File::userDocumentsDirectory);
            const auto files = "*." + lib.extension();
            if (r == idSaveNew)
            {
                dir.createDirectory();
                const auto last = lib.lastLoaded() >= userIndex ? lib.userName() : String ("My preset");
                ask ("Save " + lib.pluginName() + " Preset", dir.getChildFile (last + "." + lib.extension()), files,
                     FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting,
                     [this] (const File& f)
                     {
                         const auto now = lib.folder();
                         if (f.getParentDirectory() != now && ! f.isAChildOf (now)) { lib.setFolder (f.getParentDirectory()); lib.refresh (1500); lib.takeCopied(); }
                         saveTo (f);                                        // le dossier choisi devient celui des presets
                     });
            }
            else if (r == idLoadFrom)
                ask ("Load " + lib.pluginName() + " Preset", start, files, FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this] (const File& f) { loadFrom (f); });
            else if (r == idFolder || r == idFolderAll)
                ask (r == idFolder ? "Folder for the " + lib.pluginName() + " presets" : String ("Folder for the presets of all pedals (one sub-folder each)"), start, "*",
                     FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                     [this, all = r == idFolderAll] (const File& f) { if (all) lib.setCommonRoot (f); else lib.setFolder (f); folderChanged(); });
            else if (r == idFolderDefault) { lib.useDefaultFolder(); folderChanged(); }
            else if (r == idOpenFolder)    { dir.createDirectory(); dir.startAsProcess(); }
            return true;
        }

        // boutons d'enregistrement et de suppression sur la facade
        void saveNew()         { handle (idSaveNew); }
        bool canDelete() const { return lib.lastLoaded() >= userIndex; }
        void deleteCurrent()
        {
            lib.refresh (500);
            const int i = canDelete() ? lib.indexOfCurrent() : -1;
            if (i >= 0) askDelete (lib.list()[(size_t) i]);
        }

        // fleches : presets usine (0 a numFactory - 1) puis ceux du dossier, a partir du dernier preset charge
        template <typename LoadFactory>
        void step (int delta, int current, int numFactory, LoadFactory&& loadFactory)
        {
            lib.refresh (150);
            const auto list = lib.list();
            const int total = numFactory + (int) list.size(), at = current >= 0 ? current : lib.lastLoaded();
            int pos = at;
            if (at >= userIndex) { const int i = lib.indexOfCurrent(); pos = i >= 0 ? numFactory + i : delta > 0 ? numFactory - 1 : numFactory; }
            else if (at < 0 || at >= numFactory) pos = delta > 0 ? -1 : 0;
            for (int n = 0; n < total; ++n)
            {
                pos = (pos + delta + total) % total;
                if (pos < numFactory) { loadFactory (pos); return; }
                if (lib.load (list[(size_t) (pos - numFactory)].file)) return;        // fichier illisible : on passe au suivant
            }
        }

        Library& lib;

    private:
        // une ligne par preset ; les sous-dossiers du dossier deviennent des sous-menus
        void fill (PopupMenu& m, int firstId, int cur, const String& suffix) const
        {
            String group; PopupMenu sub;
            auto close = [&] { if (group.isNotEmpty()) NineHandsMenu::addSubMenu (m, group.replace ("/", "  /  "), sub, NineHandsMenu::icoFolder); sub = {}; };
            for (int i = 0; i < (int) shown.size(); ++i)
            {
                const auto& e = shown[(size_t) i];
                if (e.group != group) { close(); group = e.group; }
                NineHandsMenu::addItem (e.group.isEmpty() ? m : sub, firstId + i, e.name + suffix, NineHandsMenu::icoDot, true, i == cur);
            }
            close();
        }
        void fillSave (PopupMenu& m, int cur) const
        {
            NineHandsMenu::addItem (m, idSaveNew, "New Preset...", NineHandsMenu::icoSave);
            if (! shown.empty()) m.addSeparator();
            fill (m, idSave, cur, "  (overwrite)");
        }
        void ask (const String& title, const File& start, const String& pattern, int flags, std::function<void (const File&)> then)
        {
            chooser = std::make_unique<FileChooser> (title, start, pattern);
            chooser->launchAsync (flags, [safe = owner, then = std::move (then)] (const FileChooser& fc)
            {
                const auto f = fc.getResult();
                if (safe != nullptr && f != File()) then (f);
            });
        }
        void saveTo (const File& f)   { const bool ok = lib.save (f); lib.refresh (0); say (ok ? "Saved  " + lib.userName() : String ("Could not save here")); }
        void loadFrom (const File& f) { if (! lib.load (f)) say ("Could not load this preset"); }
        // confirmation, puis corbeille (jamais efface pour de bon sur un disque local)
        void askDelete (const Entry& e)
        {
            AlertWindow::showOkCancelBox (MessageBoxIconType::QuestionIcon, "Delete Preset", "Delete the preset \"" + e.name + "\"?", "Delete", "Cancel", owner.getComponent(),
                ModalCallbackFunction::create ([this, safe = owner, e] (int r)
                {
                    if (safe == nullptr || r != 1) return;
                    const bool ok = e.file.moveToTrash();
                    lib.refresh (500);
                    say (ok ? "Deleted  " + e.name : String ("Could not delete this preset"));
                }));
        }
        void folderChanged()
        {
            lib.refresh (1500);
            const int n = lib.takeCopied();
            say ("Preset folder  " + lib.folder().getFileName() + (n > 0 ? "  (" + String (n) + (n > 1 ? " presets copied)" : " preset copied)") : String()));
        }

        Component::SafePointer<Component> owner;
        Say say;
        std::vector<Entry> shown;
        std::unique_ptr<FileChooser> chooser;
    };
}
