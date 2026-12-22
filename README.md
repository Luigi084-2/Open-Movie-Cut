<p align="center"><img src="resources/open-movie-cut.svg" width="140" alt=""></p>
<h1 align="center">Open-Movie-Cut</h1>
<p align="center">Un logiciel de montage vidéo libre, natif et rapide, pour Windows et Linux.<br><i>A free, native and fast video editor for Windows and Linux.</i></p>
<p align="center"><b>Un projet de logiciel par Luigi Laplace</b><br><i>A software project by Luigi Laplace</i></p>

<p align="center">
<a href="../../releases/latest/download/Open-Movie-Cut-Windows.exe"><img src="https://img.shields.io/badge/T%C3%A9l%C3%A9charger-Windows%2010%20%2F%2011-ff8a00?style=for-the-badge" alt="Télécharger pour Windows"></a>
<a href="../../releases/latest/download/Open-Movie-Cut-Ubuntu-Debian.deb"><img src="https://img.shields.io/badge/T%C3%A9l%C3%A9charger-Ubuntu%20%2F%20Debian-e52e71?style=for-the-badge" alt="Télécharger pour Ubuntu et Debian"></a>
<a href="../../releases/latest/download/Open-Movie-Cut-Fedora.rpm"><img src="https://img.shields.io/badge/T%C3%A9l%C3%A9charger-Fedora-00b8e6?style=for-the-badge" alt="Télécharger pour Fedora"></a>
<br><a href="../../releases">Toutes les versions / All versions</a>
</p>

![Transitions](docs/transitions.png)

<table>
<tr><td width="50%"><img src="docs/colours.png" alt="Colorimétrie"><br>Colorimétrie : roues, histogramme, styles, LUT<br><i>Colour grading: wheels, histogram, styles, LUTs</i></td>
<td width="50%"><img src="docs/tracking.png" alt="Suivi d'objet"><br>Suivi d'objet, avec un titre accroché<br><i>Object tracking, with an attached title</i></td></tr>
<tr><td><img src="docs/sounds.png" alt="Retouche du son"><br>Égaliseur, compresseur, réverbération, volume perçu<br><i>Equaliser, compressor, reverb, loudness</i></td>
<td><img src="docs/main.png" alt="Montage"><br>Montage et titres<br><i>Editing and titles</i></td></tr>
<tr><td align="center"><img src="docs/export.png" alt="Export"><br>Son compressé par défaut<br><i>Compressed sound by default</i></td>
<td align="center"><img src="docs/export-flac.png" alt="Export FLAC"><br>Sans perte au choix, jusqu'à 32 bits / 384 kHz<br><i>Lossless on demand, up to 32 bit / 384 kHz</i></td></tr>
</table>

![Les transitions / All the transitions](docs/transitions-all.png)

> **Bêta 0.2** : utilisable, mais encore jeune. / **Beta 0.2**: usable, still young.

## Français

**Ce que fait la 0.2**
- Import par glisser-déposer (fichiers et dossiers), bibliothèque avec vignettes et formes d'onde
- Montage multipiste : ciseaux, ajustement, aimantation, fondus, copier-coller, annulation illimitée
- **91 transitions** prêtes à l'emploi, animées au survol, à glisser sur une coupe ; le son s'enchaîne tout seul
- **Colorimétrie** : roues ombres / tons moyens / hautes lumières, exposition, contraste, balance des blancs, 20 styles, LUT `.cube`, réglage automatique, histogramme et forme d'onde
- **Suivi d'objet** (position, taille, rotation) : flouter ou pixeliser une plaque ou un visage, attacher un titre, stabiliser
- **Retouche du son** : égaliseur 5 bandes, coupe-bas et coupe-haut, porte de bruit, compresseur, réverbération, volume perçu en LUFS, 15 styles
- Titres, position, échelle, rotation, opacité, avec déplacement direct dans l'aperçu
- Rendu **Vulkan**, repli automatique sur le processeur
- Export H.264, H.265, AV1 avec **NVENC, AMF, Quick Sync, VAAPI** ou le processeur
- Projets jusqu'en **8K** (8192 × 4320) et **120 i/s**, avec copies légères automatiques pour un aperçu fluide
- Son au choix : **compressé** (AAC, MP3, Opus) ou **sans perte** (FLAC, ALAC, WAV) de 16 à 32 bits et de 44,1 à 384 kHz, avec ou sans image
- Mixage en 64 bits : un son non modifié ressort identique au bit près ; conversion de fréquence SoX haute précision
- Sauvegarde automatique, récupération après plantage, français et anglais

**Installer** : fichiers sur la page [Releases](../../releases).
- Windows 10/11 : `…-setup.exe`
- Ubuntu 24.04+, Debian 13+ : `sudo apt install ./open-movie-cut_*.deb`
- Fedora : `sudo dnf install ./open-movie-cut-*.rpm`

**Raccourcis** : Espace lecture · S couper · C ciseaux · V sélection · T titre · Suppr / Maj+Suppr supprimer / refermer le trou · K suivre un objet · Ctrl+T fondu enchaîné · N aimant · Ctrl+molette zoom · Alt+molette hauteur des pistes · Alt+clic un seul clip d'une paire image + son

**Prévu**
- 0.3 : objets 3D (STL, OBJ, STEP) avec matériaux réalistes, images clés et trajectoires
- 0.4 : mode stream (scènes, capture d'écran, webcam, micro, RTMP)
- 0.5 et + : couleurs 10 bits et HDR, décodage par la carte graphique, masques, réduction de bruit

## English

**What 0.2 does**: drag and drop import, multi-track editing (razor, trim, magnet, fades, unlimited undo), **91 transitions**, **colour grading** (wheels, LUTs, 20 styles, scopes), **object tracking** (hide a number plate, attach a title, stabilise), **sound tools** (equaliser, compressor, gate, reverb, loudness), titles, direct manipulation in the preview, **Vulkan** rendering with CPU fallback, H.264 / H.265 / AV1 export through **NVENC, AMF, Quick Sync, VAAPI** or the CPU, projects up to **8K** and **120 fps** with automatic proxies, **compressed or lossless sound** (AAC, MP3, Opus, FLAC, ALAC, WAV, up to 32 bit / 384 kHz, bit-perfect 64-bit mixing), sound-only export, autosave and crash recovery.

**Planned**: 3D objects (STL, OBJ, STEP) with realistic materials, keyframes and paths (0.3), live streaming (0.4), 10-bit and HDR colour, GPU decoding, noise reduction (0.5+).

## Compiler / Build

Qt ≥ 6.4, CMake, Ninja, a C++20 compiler, Vulkan headers and FFmpeg 7+ development files
([BtbN `gpl-shared` builds](https://github.com/BtbN/FFmpeg-Builds/releases) work on both systems).

```sh
cmake -B build -G Ninja -DFFMPEG_ROOT=/path/to/ffmpeg
cmake --build build
ctest --test-dir build
```

Command line export: `open-movie-cut film.omc --export film.mp4 --encoder h264_nvenc` (or `--export film.flac`)

## Architecture

| Folder | Role |
|---|---|
| `src/core` | Project model (plain values), editing operations, undo |
| `src/media` | FFmpeg decoding, audio mixing, thumbnails and waveforms |
| `src/render` | Vulkan compute compositor and CPU fallback, both built from `effects.glsl`; titles |
| `src/track` | Object tracking (optical flow) |
| `src/engine` | Playback (sound card is the clock), four-stage export pipeline |
| `src/ui` | Qt interface |
| `src/update` | Signed updates (Ed25519) |

Each thread works on an immutable snapshot of the project, so nothing has to lock while you edit.

## Crédits / Credits

**Luigi Laplace** ([@Luigi084](https://github.com/Luigi084)) : auteur du projet / project author.

Open-Movie-Cut s'appuie sur / is built on Qt, FFmpeg, Vulkan, miniaudio, Monocypher ([détails / details](THIRD_PARTY.md)).

## Licence

[GPL-3.0-or-later](LICENSE) © 2026 Luigi Laplace. Third-party software: [THIRD_PARTY.md](THIRD_PARTY.md).
