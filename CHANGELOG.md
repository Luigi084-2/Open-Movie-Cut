## 0.4.0 beta

- Studio direct (menu Fichier, Ctrl+Maj+D) : scènes et sources disposées à la souris, écran, fenêtre, webcam, image, vidéo, texte, montage en cours
- Diffusion vers Twitch, YouTube, Kick, Facebook, RTMP, RTMPS et SRT, plusieurs à la fois ; si un serveur coupe, il est rappelé tout seul
- Enregistrement MKV ou MP4 pendant le direct, son compressé ou FLAC 24 bits, placé dans la bibliothèque
- Mixeur : micro et son de l'ordinateur, retouche, retard, niveaux ; les horloges des cartes son sont recalées en continu
- Transitions entre les scènes, touches F1 à F12
- Fond vert, dans le studio et au montage
- Au changement de scène, la nouvelle scène arrive dès l’image suivante, avec toutes ses sources, et en même temps que le son

## 0.3.1 beta

- Mise à jour en un clic : une seule fenêtre montre les nouveautés, télécharge, installe et relance le logiciel sur le projet en cours
- « Sauter cette version » pour ne plus la proposer au démarrage
- Relancé à la main sur un logiciel déjà installé, l'installeur Windows met à jour sans reposer ses questions

## 0.3.0 beta

- Objets 3D dans la vidéo : import STEP, IGES, BREP, STL, OBJ et PLY, avec les couleurs et les pièces du fichier
- Rendu réaliste par lancer de rayons (carte graphique ou processeur) : ombres, reflets, transparence, flou de mouvement
- 28 matériaux ; peinture de tout l'objet, d'une pièce ou d'une surface en cliquant dans l'image
- Flèches et anneaux pour déplacer et pivoter sur chaque axe, images clés, 10 animations toutes prêtes
- Chemin dessiné dans l'image, visible avant de lancer l'export
- 5 ambiances lumineuses, ombre et reflet au sol, réglages de caméra
- L'export refuse un projet dont un fichier est introuvable, au lieu d'afficher un message trompeur

## 0.2.0 beta

- 91 transitions prêtes à l'emploi (fondus, volets, formes, mouvements, zooms, 3D, lumière, artistiques), avec fondu enchaîné du son
- Colorimétrie : roues, curseurs, 20 styles, LUT .cube, réglage automatique, histogramme et forme d'onde
- Suivi d'objet : flouter, pixeliser, attacher un titre, stabiliser
- Retouche du son : égaliseur, filtres, porte de bruit, compresseur, réverbération, volume perçu (LUFS), 15 styles
- Limiteur : le son ne sature plus quand plusieurs pistes s'additionnent

## 0.1.0 beta

Première version / First version.

- Montage multipiste : glisser-déposer, ciseaux, ajustement, aimantation, fondus, copier-coller, annulation illimitée
- Titres, position / échelle / rotation / opacité, déplacement direct dans l'aperçu
- Rendu Vulkan (repli automatique sur le processeur), lecture synchronisée sur le son
- Export H.264, H.265 et AV1 : NVENC, AMF, Quick Sync, VAAPI ou processeur
- Projets jusqu'en 8K et 120 i/s, copies légères automatiques pour l'aperçu
- Son compressé (AAC, MP3, Opus) ou sans perte (FLAC, ALAC, WAV) jusqu'à 32 bits / 384 kHz, export du son seul
- Sauvegarde automatique et récupération après un plantage
- Français et anglais ; Windows, Debian/Ubuntu, Fedora
