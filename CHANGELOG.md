# Omi - historique des modifications

## 1.4.1 (25 déc. 2026)
- Une taille de fenêtre changée à la main (menu Plugin Size ou coin tiré à la souris) vaut tant que la session est ouverte, même si la fenêtre est fermée puis rouverte. Elle n'est plus enregistrée : à la réouverture du projet, la fenêtre est à la taille par défaut.

## 1.4.0 (25 déc. 2026)
- Enregistrement dans la piste MIDI : à la fin de chaque prise, Omi convertit l'audio enregistré en notes et pose un clip MIDI sur la piste de l'instrument, aux mêmes bornes que le clip audio. Notes, longueurs, vélocités et bends se retouchent ensuite dans l'éditeur MIDI.
- Le clip est plus précis que le MIDI en direct : la prise est relue en entier, chaque note commence au coup de médiator, sans délai de détection, et s'arrête quand la corde est étouffée.
- En lecture, un clip MIDI remplace le MIDI en direct : jamais de notes doublées. L'écran affiche MIDI ITEM.
- Nouvelle prise au même endroit : le clip précédent est remplacé ; s'il a été retouché, il est gardé, muet. Pendant la prise, les clips MIDI déjà là se taisent.
- Audio déjà enregistré : Convert Selected Audio Items To MIDI et Convert All Audio Items Of This Track To MIDI (clic sur l'écran ou clic droit).
- Footswitch : là où Omi était en BYPASS pendant la prise, le clip reste vide.
- Écran : REC MIDI pendant l'enregistrement, puis l'avancement de la conversion et le nombre de notes.
- Options au clic droit : Record A MIDI Item With Each Take et MIDI Items Replace The Live MIDI On Playback, enregistrées avec le projet.
- Un envoi de son vers un bus (réverbe, groupe) n'est plus pris pour la piste MIDI.

## 1.3.0 (25 déc. 2026)
- La fenêtre s'ouvre tout de suite à la bonne taille : la taille par défaut choisie, jamais une autre avant.
- Une taille changée dans une fenêtre (menu Plugin Size ou coin tiré à la souris) est gardée, à la taille exacte, et enregistrée avec le projet.
- Default Size : une taille par défaut pour ce plugin (This Plugin) ou pour tous les plugins NINE HANDS | DSP (All My Plugins). Le dernier choix gagne : il s'applique à toutes les fenêtres, dans tous les projets.
- Un preset rappelé ou une annulation ne change jamais la taille d'une fenêtre.

## 1.2.0 (25 déc. 2026)
- Hauteur des notes : juste dès l'attaque, même sur une corde grave et détendue qui monte sous le coup de médiator. Avant, la note partait souvent un demi-ton trop haut.
- Rapidité : les notes partent environ 10 ms plus tôt en Fast (G#1 : 23 ms au lieu de 36, D2 : 17 au lieu de 26, A2 : 13 au lieu de 22).
- Bends, vibratos et glissements : la hauteur suit la corde avec environ 6 ms de retard au lieu de 23, à quelques cents près, y compris en accordage grave. Une note tenue sans bend est envoyée exactement juste.
- BEND : toute la plage choisie sert vraiment ; un bend d'un ton en ±2 ne relance plus la note.
- Power chords graves : la fondamentale est reconnue beaucoup plus souvent, et plus vite.
- Moins de notes doublées quand le médiator touche la corde juste avant de la pincer.
- Hammer-ons, pull-offs et slides en CHROMA : suivis en environ 30 ms au lieu de 48, presque plus aucun de manqué.
- Octave jouée juste après une corde grave étouffée : mieux reconnue.
- Ce qu'Omi a appris de vos cordes est gardé tant que le projet reste ouvert.

## 1.1.0 (25 déc. 2026)
- Presets dans un dossier : Load User Preset, Save User Preset et Preset Folder (clic sur la barre de presets ou clic droit) enregistrent et chargent autant de presets que voulu dans le dossier choisi, sous-dossiers compris. Un dossier par pédale, ou un seul pour toutes les pédales.
- Les anciens presets User 1 à 9 sont repris automatiquement dans ce dossier.
- Barre de presets : les flèches ◀ ▶ restent toujours affichées, même pendant un réglage, et parcourent les presets d'usine puis ceux du dossier.
- Le menu des presets s'ouvre centré sur la barre.
- L'écran des presets n'est plus jamais vide : le nom du preset reste affiché, suivi de « * » dès qu'un réglage a changé.
- Taille par défaut de la fenêtre : elle est gardée dans tous les cas (projet rouvert, chaîne ou preset rappelé), et les fenêtres déjà ouvertes la suivent.
- Potards toujours nets en rotation (plus de flou).
- Menus communs avec une majuscule à chaque mot.

## 1.0.13 (23 déc. 2026)
- Play feel : Fast par défaut (environ 4 ms de moins que Normal). Normal et Stable restent au clic droit.
- Lowest MIDI note out : nouveau choix G#0 (basse 5 cordes accordée en Sol#), par défaut. Off, E1, B0 et A0 restent disponibles.
- Lowest note : nouveau choix G#1 (7 cordes en Sol#). Avec TRANS à -12, la corde grave de la guitare envoie G#0.
- Les projets déjà enregistrés gardent leurs réglages.

## 1.0.12 (23 déc. 2026)
- Rythmiques rapides : les coups de médiator répétés sur la même note (doubles croches, gallop, palm mute) sont tous suivis. Une note peut être rejouée toutes les 45 ms ; avant, une ré-attaque à moins de 120 ms était ignorée (une note sur deux en doubles croches).
- Nouvelle détection des attaques : énergie, aigus et 7 bandes de fréquences surveillées en même temps, y compris sur une corde qui sonne encore.
- Power chords : l'accord fondamentale + quinte (avec ou sans octave) est reconnu et envoie sa fondamentale au lieu de la quinte.
- Moins de notes parasites : un bruit de frette, une corde étouffée ou une fin de note ne déclenche plus de note ; un changement de note sans attaque (hammer-on, slide) doit tenir environ 32 ms.
- Octave hold : vérifie que la première corde sonne vraiment encore ; un riff grave / octave en palm mute passe en entier.
- Écran : la note affichée est toujours celle qui est jouée, sans passage furtif sur une autre note.
- Potards : plus de flou de mouvement, ils restent nets pendant la rotation.
- Extrême grave (La0, Do1) : plus de fausse note au début de l'attaque.

## 1.0.11 (20 déc. 2026)
- Nom de fabricant « Nine Hands DSP » au lieu de « NINE HANDS | DSP » : REAPER range désormais le plugin dans le dossier « Nine Hands DSP » (il coupait l'ancien nom au « | » et affichait « NINE HANDS »). Les projets existants retrouvent le plugin normalement.

## 1.0.10 (30 nov. 2026)
- Taille de la fenetre : a chaque ouverture d'un projet, d'une chaine ou d'un preset, la fenetre s'ouvre a la taille par defaut choisie (clic droit > Plugin size > Default size). Une taille choisie pour une seule fenetre reste valable jusqu'a la fermeture de REAPER.

