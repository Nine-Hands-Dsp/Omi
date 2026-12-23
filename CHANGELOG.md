# Omi - historique des modifications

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

