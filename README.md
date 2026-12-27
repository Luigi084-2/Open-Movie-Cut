<p align="center"><img src="resources/open-movie-cut.svg" width="140" alt=""></p>
<h1 align="center">Open-Movie-Cut</h1>
<p align="center">Un logiciel de montage vidéo libre, natif et rapide, pour Windows, Mac et Linux.<br><i>A free, native and fast video editor for Windows, Mac and Linux.</i></p>
<p align="center"><b>Un projet de logiciel par Luigi Laplace</b><br><i>A software project by Luigi Laplace</i></p>

<p align="center">
<a href="../../releases/latest/download/Open-Movie-Cut-Windows.exe"><img src="https://img.shields.io/badge/T%C3%A9l%C3%A9charger-Windows%2010%20%2F%2011-ff8a00?style=for-the-badge" alt="Télécharger pour Windows"></a>
<a href="../../releases/latest/download/Open-Movie-Cut-Mac.dmg"><img src="https://img.shields.io/badge/T%C3%A9l%C3%A9charger-Mac%20Apple%20%2B%20Intel-9b94b5?style=for-the-badge" alt="Télécharger pour Mac"></a>
<a href="../../releases/latest/download/Open-Movie-Cut-Ubuntu-Debian.deb"><img src="https://img.shields.io/badge/T%C3%A9l%C3%A9charger-Ubuntu%20%2F%20Debian-e52e71?style=for-the-badge" alt="Télécharger pour Ubuntu et Debian"></a>
<a href="../../releases/latest/download/Open-Movie-Cut-Fedora.rpm"><img src="https://img.shields.io/badge/T%C3%A9l%C3%A9charger-Fedora-00b8e6?style=for-the-badge" alt="Télécharger pour Fedora"></a>
<br><a href="../../releases">Toutes les versions / All versions</a>
</p>

![Vitesse variable et lecture à l'envers / Variable speed and reverse playback](docs/speed.png)

![Un montage imbriqué, ouvert / A nested edit, opened](docs/nested.png)

![Une vidéo dans les lettres d'un titre / A video inside the letters of a title](docs/texts.png)

![Formes et textes animés, dessinés sur la vidéo / Animated shapes and texts, drawn on the video](docs/shapes.png)

![Un personnage animé et un objet dans la même scène / An animated character and an object in one scene](docs/scene.png)

![La caméra virtuelle / The virtual camera](docs/camera.png)

![Des particules posées dans la vidéo / Particles in the video](docs/particles.png)

![Le studio direct / The live studio](docs/studio.png)

![Ralenti fluide : les images manquantes sont générées / Smooth slow motion: the missing pictures are generated](docs/slow-motion.png)

![Objet 3D accroché à un objet suivi / A 3D object attached to a tracked one](docs/tracking-3d.png)

![Multicaméra : les angles en direct / Multicam: every angle live](docs/multicam.png)

![Un masque sur une image HDR, avec un sous-titre / A mask on an HDR picture, with a subtitle](docs/mask.png)

![Objet 3D peint et posé dans une vidéo / A painted 3D object in a video](docs/3d.png)

<table>
<tr><td width="50%"><img src="docs/3d-path.png" alt="Chemin d'un objet 3D"><br>Le chemin de l'objet, dessiné dans l'image<br><i>The path of the object, drawn in the picture</i></td>
<td width="50%"><img src="docs/3d-rotate.png" alt="Rotation d'un objet 3D"><br>Rotation sur les trois axes<br><i>Rotation on the three axes</i></td></tr>
<tr><td><img src="docs/keys.png" alt="Images clés et courbes"><br>Images clés et courbes sur les réglages<br><i>Keyframes and curves on the settings</i></td>
<td><img src="docs/layer.png" alt="Calque d'effets"><br>Calque d'effets, sur tout ce qui est dessous<br><i>Effect layer, over everything below</i></td></tr>
<tr><td colspan="2"><img src="docs/transitions.png" alt="Transitions"><br>91 transitions<br><i>91 transitions</i></td></tr>
<tr><td width="50%"><img src="docs/colours.png" alt="Colorimétrie"><br>Colorimétrie : roues, histogramme, styles, LUT<br><i>Colour grading: wheels, histogram, styles, LUTs</i></td>
<td width="50%"><img src="docs/tracking.png" alt="Suivi d'objet"><br>Suivi d'objet, avec un titre accroché<br><i>Object tracking, with an attached title</i></td></tr>
<tr><td><img src="docs/sounds.png" alt="Retouche du son"><br>Égaliseur, compresseur, réverbération, volume perçu<br><i>Equaliser, compressor, reverb, loudness</i></td>
<td><img src="docs/main.png" alt="Montage"><br>Montage et titres<br><i>Editing and titles</i></td></tr>
<tr><td align="center"><img src="docs/export.png" alt="Export"><br>Son compressé par défaut<br><i>Compressed sound by default</i></td>
<td align="center"><img src="docs/export-flac.png" alt="Export FLAC"><br>Sans perte au choix, jusqu'à 32 bits / 384 kHz<br><i>Lossless on demand, up to 32 bit / 384 kHz</i></td></tr>
<tr><td colspan="2" align="center"><img src="docs/export-hdr.png" alt="Export HDR"><br>Export HDR en 10 bits<br><i>10-bit HDR export</i></td></tr>
<tr><td colspan="2" align="center"><img src="docs/free-mask.png" alt="Masque tracé à la main"><br>Masque tracé à la main<br><i>Hand-drawn mask</i></td></tr>
<tr><td align="center"><img src="docs/export-60.png" alt="Export à 60 images par seconde"><br>De 30 à 60 ou 120 i/s à l'export<br><i>From 30 to 60 or 120 fps on export</i></td>
<td><img src="docs/tracking-shape.png" alt="Zone de suivi tracée à la main"><br>Zone suivie et floutée tracée à la main<br><i>Tracked and blurred area drawn by hand</i></td></tr>
</table>

![Les matériaux 3D / 3D materials](docs/materials.png)

![Les transitions / All the transitions](docs/transitions-all.png)

> **Bêta 0.10.0** : utilisable, mais encore jeune. / **Beta 0.10.0**: usable, still young.

## Français

**Ce que fait la 0.10.0**
- **Mac** : une seule application universelle, pour les puces Apple et Intel ; rendu sur la carte graphique (Metal), encodeurs VideoToolbox, capture d'écran, de fenêtre, de caméra et du son de l'ordinateur
- **Vitesse variable** dans un clip, à la courbe ou avec des modèles ; **lecture à l'envers** et **arrêt sur image**, image et son
- **Montages imbriqués** : une séquence devient un clip, qu'on ouvre d'un double-clic
- **Modes de fusion** (22) et **découpe par le clip du dessus** : une vidéo dans les lettres d'un titre, un effet limité à une forme
- **Textes animés** par lettre, mot ou ligne, avec 13 styles tout prêts ; contour, dégradé, bandeau, espacements
- **Formes** toutes prêtes ou tracées à la main, qui peuvent se dessiner à l'écran ; flèches, cadres, bulles, soulignements
- **Fond vert précis** : nettoyage du fond et du sujet, contour resserré ou adouci, vue du détourage
- **Personnages et scènes animés** glTF, GLB et FBX, avec leur squelette et leurs textures ; mouvements enchaînés en douceur, y compris ceux d'autres fichiers du même squelette
- **Scènes 3D** à plusieurs objets, **caméra virtuelle** animée avec flou de profondeur, 9 mouvements tout prêts, décor et sol au choix
- **Images clés** sur presque tous les réglages (image, couleurs, masque, effets, son), avec un panneau **Courbes** pour les déplacer et choisir leur mouvement
- **Calques d'effets** : un seul réglage pour tout ce qui est dessous ; flou, halo lumineux, franges de couleur, glitch, pixels, vagues, vieille cassette
- **Particules** : 16 modèles (neige, pluie, feu, fumée, étincelles, feu d'artifice, confettis…), tous réglables, qui peuvent suivre un objet
- **Images générées** : de 30 à 60 ou 120 i/s, et ralentis fluides ; un réseau de neurones (RIFE, en Vulkan) suit chaque mouvement et dessine les images qui manquent, sur votre ordinateur
- **Vitesse** de chaque clip, de 5 à 2000 %, en gardant la hauteur du son ou comme une bande magnétique
- **Multicaméra** : les caméras se calent par leur son, et les touches 1 à 9 changent d'angle pendant la lecture
- **Image de cinéma** : 10 et 12 bits de bout en bout, projet standard ou **HDR**, caméras **LOG** (Sony, Canon, Panasonic, Nikon, Fujifilm, DJI, Apple, ARRI, RED, Blackmagic), images **EXR** et DPX, suites d'images
- **Masques** à tirer sur l'image ou tracés à la main, qui peuvent suivre un objet ; réduction du bruit ; **sous-titres** SRT et VTT
- **Studio direct** : scènes, capture d'écran et de fenêtre, webcam, fond vert, textes, vidéos et montage en cours, disposés à la souris
- **Diffusion** vers Twitch, YouTube, Kick, Facebook ou toute adresse RTMP, RTMPS et SRT, plusieurs à la fois, avec reconnexion automatique
- **Enregistrement en même temps**, son sans perte au choix, placé tout seul dans la bibliothèque ; mixeur avec retouche du son par micro ; 91 transitions entre les scènes
- **Objets 3D** : STEP, IGES, BREP, STL, OBJ et PLY, posés dans la vidéo avec ombres, reflets et flou de mouvement
- **Peinture réaliste** : 28 matériaux (peinture auto, métaux, bois, carbone, verre, impression 3D…), sur tout l'objet, une pièce ou une surface, en cliquant dessus
- **Déplacement et rotation sur tous les axes** à la souris, images clés, 10 animations toutes prêtes, **chemin dessiné dans l'image**, 5 ambiances lumineuses
- Import par glisser-déposer (fichiers et dossiers), bibliothèque avec vignettes et formes d'onde
- Montage multipiste : ciseaux, ajustement, aimantation, fondus, copier-coller, annulation illimitée
- **91 transitions** prêtes à l'emploi, animées au survol, à glisser sur une coupe ; le son s'enchaîne tout seul
- **Colorimétrie** : roues ombres / tons moyens / hautes lumières, exposition, contraste, balance des blancs, 20 styles, LUT `.cube`, réglage automatique, histogramme et forme d'onde
- **Suivi d'objet** (position, taille, rotation) : zone rectangulaire, ellipse ou tracée à la main ; flouter ou pixeliser une plaque ou un visage, attacher un titre ou un **objet 3D**, stabiliser
- **Retouche du son** : égaliseur 5 bandes, coupe-bas et coupe-haut, porte de bruit, compresseur, réverbération, volume perçu en LUFS, 15 styles
- Titres, position, échelle, rotation, opacité, avec déplacement direct dans l'aperçu
- Rendu **Vulkan** (sur Metal pour les Mac), repli automatique sur le processeur
- Export H.264, H.265, AV1 avec **NVENC, AMF, Quick Sync, VideoToolbox, VAAPI** ou le processeur, en 8 ou 10 bits, HDR HLG ou HDR10 ; **ProRes**, **DNxHR** et suites d'images PNG, TIFF ou EXR pour les échanges avec d'autres logiciels
- Projets jusqu'en **8K** (8192 × 4320) et **120 i/s**, avec copies légères automatiques pour un aperçu fluide
- Son au choix : **compressé** (AAC, MP3, Opus) ou **sans perte** (FLAC, ALAC, WAV) de 16 à 32 bits et de 44,1 à 384 kHz, avec ou sans image
- Mixage en 64 bits : un son non modifié ressort identique au bit près ; conversion de fréquence SoX haute précision
- Sauvegarde automatique, récupération après plantage, français et anglais

**Installer** : fichiers sur la page [Releases](../../releases).
- Windows 10/11 : `…-setup.exe`
- Mac (macOS 14 et plus sur puce Apple, macOS 13 et plus sur Intel) : ouvrir `…-macos-universal.dmg` et glisser l'application dans Applications. L'application n'est pas signée par Apple : au premier lancement, macOS la refuse. Il faut alors aller dans Réglages Système ▸ Confidentialité et sécurité, puis cliquer sur « Ouvrir quand même ». La diffusion en SRT n'existe pas sur Mac.
- Ubuntu 24.04+, Debian 13+ : `sudo apt install ./open-movie-cut_*.deb`
- Fedora : `sudo dnf install ./open-movie-cut-*.rpm`

**Raccourcis** : Espace lecture · S couper · C ciseaux · V sélection · T titre · D dessiner une forme · R à l'envers · F arrêt sur image · Ctrl+G imbriquer · L calque d'effets · Alt+← / Alt+→ image clé précédente / suivante · Suppr / Maj+Suppr supprimer / refermer le trou · K suivre un objet · Ctrl+T fondu enchaîné · Ctrl+Maj+R moitié de la vitesse · Ctrl+R vitesse normale · N aimant · Ctrl+molette zoom · Alt+molette hauteur des pistes · Alt+clic un seul clip d'une paire image + son. Sur Mac, ⌘ remplace Ctrl et ⌫ supprime.

**Prévu**
- 1.0 : stabilisation automatique des plans qui tremblent, mixeur de pistes, finitions et essais sur de vraies machines

## English

**What 0.10.0 does**: **Mac** version, one universal application for Apple and Intel processors (macOS 14+ and 13+), drawing on the graphics card through Metal, VideoToolbox encoders, capture of screens, windows, cameras and the sound of the computer; **variable speed** inside a clip, from a curve or ready-made ramps, **reverse playback** and **freeze frames**; **nested edits**, opened with a double click; 22 **blending modes** and **mattes** (a video inside a title, an effect limited to a shape); **animated texts** by letter, word or line with 13 ready-made styles; **shapes**, ready-made or drawn by hand, that can draw themselves on screen; **precise keying** (clean plate and subject, tighter or softer edge, matte view); **animated characters and scenes** (glTF, GLB, FBX, with skeletons, textures and movements blended into each other, also taken from other files), several objects in one scene, a **virtual camera** with depth of field and ready-made moves; **keyframes** on nearly every setting with a curve editor, **effect layers** (blur, glow, colour fringes, glitch, pixels, waves, old tape), **particles** (16 presets, all adjustable, able to follow an object); **generated pictures** (30 to 60 or 120 fps, smooth slow motion, with the RIFE network on Vulkan, on your own computer); clip speed from 5 to 2000 % with the pitch kept; **multicam** lined up by sound, cut live with keys 1 to 9; **cinema picture** (10 and 12 bit throughout, SDR or HDR projects, LOG cameras, EXR, DPX and image sequences, HLG, HDR10, ProRes and DNxHR export); masks, hand-drawn ones included, noise reduction, subtitles; **live studio** (scenes, screen, window and camera capture, green screen, sound mixer, streaming to several RTMP, RTMPS or SRT servers while recording); **3D objects** (STEP, IGES, BREP, STL, OBJ, PLY) ray traced into the video with 28 realistic materials, painting by click, handles on every axis, keyframes, ready-made animations and paths drawn in the picture; drag and drop import, multi-track editing (razor, trim, magnet, fades, unlimited undo), **91 transitions**, **colour grading** (wheels, LUTs, 20 styles, scopes), **object tracking** (areas of any shape; hide a number plate, attach a title or a 3D object, stabilise), **sound tools** (equaliser, compressor, gate, reverb, loudness), titles, direct manipulation in the preview, **Vulkan** rendering with CPU fallback, H.264 / H.265 / AV1 export through **NVENC, AMF, Quick Sync, VideoToolbox, VAAPI** or the CPU, projects up to **8K** and **120 fps** with automatic proxies, **compressed or lossless sound** (AAC, MP3, Opus, FLAC, ALAC, WAV, up to 32 bit / 384 kHz, bit-perfect 64-bit mixing), sound-only export, autosave and crash recovery.

**On a Mac**: open the disk image and drag the application to Applications. Apple has not signed it, so macOS refuses the first start: go to System Settings ▸ Privacy & Security and click "Open Anyway". There is no SRT streaming on Mac.

**Planned**: automatic stabilisation of shaky shots, a track mixer, polish and trials on real machines (1.0).

## Compiler / Build

Qt ≥ 6.4, CMake, Ninja, a C++20 compiler, Vulkan headers and FFmpeg 7+ development files
(`python tools/get-ffmpeg.py ff` downloads the right one on every system).

```sh
python3 tools/get-ffmpeg.py ff       # or your own FFmpeg 7+
python3 tools/get-occt.py occt      # OpenCASCADE for STEP files, or -DOMC_STEP=OFF
python3 tools/get-ncnn.py ncnn      # generated pictures, or -DOMC_FRAMEGEN=OFF
cmake -B build -G Ninja -DFFMPEG_ROOT=$PWD/ff -DCMAKE_PREFIX_PATH=$PWD/occt -DNCNN_ROOT=$PWD/ncnn
cmake --build build
ctest --test-dir build
```

Mac, universal (Qt 6.8 from its installer):

```sh
python3 tools/get-moltenvk.py mvk
cmake -B build -G Ninja "-DCMAKE_OSX_ARCHITECTURES=x86_64;arm64" -DFFMPEG_ROOT=$PWD/ff -DOpenCASCADE_DIR=$PWD/occt/lib/cmake/opencascade \
  -DNCNN_ROOT=$PWD/ncnn -DMOLTENVK_ROOT=$PWD/mvk
cmake --build build
packaging/macos/package.sh build ff dist occt mvk
```

Command line export: `open-movie-cut film.omc --export film.mp4 --encoder h264_nvenc` (or `--export film.flac`; `--fps 60` to change the rhythm)

## Architecture

| Folder | Role |
|---|---|
| `src/core` | Project model (plain values), editing operations, undo |
| `src/media` | FFmpeg decoding, 3D files, audio mixing, thumbnails and waveforms |
| `src/render` | Vulkan compute compositor and CPU fallback, both built from `effects.glsl`; titles and shapes (`Drawing.cpp`); 3D ray tracer (`trace.glsl`, on the GPU or the CPU) |
| `src/track` | Object tracking (optical flow) |
| `src/engine` | Playback (sound card is the clock), four-stage export pipeline |
| `src/ui` | Qt interface |
| `src/update` | Signed updates (Ed25519) |

Each thread works on an immutable snapshot of the project, so nothing has to lock while you edit.

## Crédits / Credits

**Luigi Laplace** ([@Luigi084](https://github.com/Luigi084)) : auteur du projet / project author.

Open-Movie-Cut s'appuie sur / is built on Qt, FFmpeg, Vulkan, OpenCASCADE, ufbx, cgltf, miniaudio, Monocypher ([détails / details](THIRD_PARTY.md)).

Modèles 3D des captures / 3D models in the pictures: [Fox](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/Fox) (PixelMannen, CC0 ; animation tomkranis, CC BY 4.0 ; conversion glTF @AsoboStudio et @scurest, CC BY 4.0), [Toy Car](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/ToyCar) (CC0).

## Licence

[GPL-3.0-or-later](LICENSE) © 2026 Luigi Laplace. Third-party software: [THIRD_PARTY.md](THIRD_PARTY.md).
