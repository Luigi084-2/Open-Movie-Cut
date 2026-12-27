## 0.10.0 beta

- Version Mac : une seule application universelle pour les puces Apple (macOS 14 et plus) et Intel (macOS 13 et plus), avec les mêmes fonctions et les mêmes projets que sous Windows et Linux
- Sur Mac : rendu, objets 3D et images générées sur la carte graphique (Metal), encodage H.264 et H.265 et lecture des vidéos par la puce vidéo (VideoToolbox)
- Studio sur Mac : capture d'un écran, d'une fenêtre, d'une caméra (l'iPhone aussi) et du son de l'ordinateur
- Mises à jour automatiques sur Mac, comme ailleurs
- Limites sur Mac : pas de diffusion en SRT ; l'application n'est pas signée par Apple, il faut l'autoriser au premier lancement

## 0.9.0 beta

- Vitesse variable : la vitesse change à l'intérieur d'un clip, avec une courbe à tirer à la souris ou 7 modèles (moment lent, temps suspendu, de plus en plus vite…) ; les images clés restent sur leur image et le son suit
- Lecture à l'envers, image et son (touche R)
- Arrêt sur image à la tête de lecture (touche F)
- Montages imbriqués : regrouper des clips en un seul (Ctrl+G), double-cliquer pour l'ouvrir, revenir au film, le défaire ; un montage peut en contenir d'autres, être placé plusieurs fois, accéléré, retourné, découpé ou recevoir des effets
- Le fil « Film ▸ Montage » au-dessus de la timeline montre toujours où l'on travaille ; l'export part toujours du film entier
- Ralentir un clip ne recouvre plus un voisin quand son image et son son n'ont pas la même longueur
- Un projet enregistré avec la 0.9 ne s'ouvre pas dans les versions précédentes

## 0.8.0 beta

- Modes de fusion : 22 façons de mélanger un clip à ce qui est dessous (produit, superposition, addition, incrustation, différence, couleur…), aussi pour les calques d'effets
- Découpe par le clip du dessus : une vidéo dans un titre ou dans une forme, selon la forme ou la lumière, et l'inverse ; un calque d'effets peut aussi être limité à une zone de cette façon
- Textes animés lettre par lettre, mot par mot ou ligne par ligne : 12 entrées et sorties, 5 mouvements continus, 13 styles tout prêts (machine à écrire, bandeau de nom, néon, or…)
- Aspect des textes : contour, dégradé, bandeau, alignement, italique, espacement des lettres et des lignes
- Formes : rectangle, ellipse, polygone, étoile, cœur, bulle, ligne, flèche, ou tracée à la main (touche D) ; dégradés, contours, tirets, tracé qui se dessine ; 17 modèles, poignées dans l'image, images clés
- Fond vert plus précis : nettoyer le fond, remplir le sujet, resserrer ou adoucir le contour, retirer ce qui est sombre ou clair, voir le détourage en noir et blanc
- Panneau Effets réorganisé, avec les textes et les formes, animés sous la souris
- Couper un titre animé en deux ne relance pas son animation
- Un projet enregistré avec la 0.8 ne s'ouvre pas dans les versions précédentes

## 0.7.0 beta

- Personnages et scènes 3D animés en glTF, GLB et FBX : squelette, animations, formes du visage, textures, relief, zones transparentes ou lumineuses
- Mouvements enchaînés en douceur sur la durée du clip (attendre, marcher, courir…), en boucle ou une fois, à la vitesse voulue, sur place ou non ; ceux d'autres fichiers du même squelette s'ajoutent aussi
- Plusieurs objets dans la même scène, avec les ombres et les reflets des uns sur les autres ; un clic dans l'image prend un objet
- Caméra virtuelle : tourner autour, se décaler, s'approcher à la souris ; images clés, 9 mouvements tout prêts (tour complet, grue, travelling, vertigo…), caméra à l'épaule
- Flou de profondeur, avec le point net au choix et animable
- Décor et sol visibles au choix : la scène devient un film à part entière, sans vidéo dessous
- Un projet enregistré avec la 0.7 ne s'ouvre pas dans les versions précédentes

## 0.6.0 beta

- Images clés sur presque tous les réglages : image, couleurs, masque, effets, particules, volume et retouche du son ; un losange à côté du réglage pose une clé
- Panneau Courbes : les clés se déplacent à la souris, avec quatre mouvements au choix (doux, régulier, rebond, fixe) ; Alt+← et Alt+→ vont d'une clé à l'autre
- Calques d'effets : un clip sans image, posé au-dessus du montage, qui règle tout ce qui est dessous (touche L)
- Effets d'image : flou, halo lumineux, rêve, franges de couleur, glitch, pixels, vagues, vieille cassette, à glisser sur un clip ou sur une place vide
- Particules : 16 modèles (neige, pluie, feu, fumée, étincelles, feu d'artifice, confettis…), entièrement réglables, à placer dans l'image, et qui peuvent suivre un objet de la vidéo
- Ajouter un titre n'efface plus un autre titre placé au même moment : il va sur une piste libre
- Un projet enregistré avec la 0.6 ne s'ouvre pas dans les versions précédentes

## 0.5.2 beta

- Images générées : un film à 30 i/s sort à 60 ou 120, chaque mouvement étant suivi et dessiné entre deux images (réseau RIFE, sur la carte graphique en Vulkan, sinon sur le processeur)
- Vitesse des clips, de 5 à 2000 %, avec ralentis fluides ; le son garde sa hauteur, ou change comme une bande magnétique
- Images par seconde au choix à l'export, et images manquantes générées, mélangées ou répétées
- Suivi : quand l'objet sort de l'image, le flou, le titre ou l'objet 3D accroché s'en va avec lui, au lieu de rester au bord
- Un objet 3D peut suivre un objet de la vidéo
- Zone de suivi au choix : rectangle, ellipse ou tracée à la main ; le décor autour ne gêne plus le suivi
- Changer les images par seconde d'un projet ne laisse plus de trou d'une image entre deux clips

## 0.5.1 beta

- Multicaméra : plusieurs enregistrements du même moment se calent tout seuls par leur son, micro séparé compris
- Panneau Angles : toutes les caméras en direct ; un clic ou les touches 1 à 9 changent d'angle, même pendant la lecture
- Le son du multicaméra n'est jamais coupé ; déplacer une coupe entre deux angles ne laisse pas de trou ; chaque caméra garde ses couleurs
- Masques tracés à la main, point par point, en courbes ou en lignes droites
- Export en suite d'images PNG, TIFF ou EXR en 16 bits, avec transparence au choix et le son à côté
- La lecture des vidéos par la carte graphique n'est plus marquée comme expérimentale

## 0.5.0 beta

- Image de cinéma : les vidéos 10 et 12 bits sont lues, étalonnées et exportées sans repasser en 8 bits
- Couleurs du fichier : S-Log3, Canon Log 2 et 3, V-Log, N-Log, F-Log et F-Log2, D-Log, Apple Log, ARRI LogC3 et LogC4, RED Log3G10, Blackmagic Film Gen 5 ; HLG et HDR10 reconnus tout seuls
- Projet HDR (Rec.2020) au choix, chaque fichier converti ; export HDR HLG, HDR10 (PQ) ou couleurs standard
- Export 10 bits en H.265 et AV1, et formats de montage ProRes 422 HQ, ProRes 4444 et DNxHR HQX
- Images EXR (lumière sans limite), DPX et suites d'images numérotées, par exemple un rendu Blender
- Masques rectangle et ellipse, à tirer sur l'image : limiter les couleurs à une zone ou découper, bord doux, suivi d'un objet
- Réduction du bruit
- Sous-titres SRT et VTT : import sur leur propre piste, export dans l'image ou en fichier .srt pour YouTube
- Lecture des vidéos par la carte graphique, en option (expérimental)
- Titres plus nets avec la carte graphique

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
