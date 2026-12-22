<p align="center"><img src="resources/open-movie-cut.svg" width="140" alt=""></p>
<h1 align="center">Open-Movie-Cut</h1>
<p align="center">Un logiciel de montage vidéo libre, natif et rapide, pour Windows et Linux.<br><i>A free, native and fast video editor for Windows and Linux.</i></p>
<p align="center"><b>Un projet de logiciel par Luigi Laplace</b><br><i>A software project by Luigi Laplace</i></p>

![Montage avec un titre / Editing with a title](docs/main.png)

<table>
<tr><td colspan="2"><img src="docs/sound.png" alt="Réglages de l'image et du son / Picture and sound settings"></td></tr>
<tr><td align="center"><img src="docs/export.png" alt="Export"><br>Son compressé par défaut<br><i>Compressed sound by default</i></td>
<td align="center"><img src="docs/export-flac.png" alt="Export FLAC"><br>Sans perte au choix, jusqu'à 32 bits / 384 kHz<br><i>Lossless on demand, up to 32 bit / 384 kHz</i></td></tr>
</table>

> **Bêta 0.1** : utilisable, mais encore jeune. / **Beta 0.1**: usable, still young.

## Français

**Ce que fait la 0.1**
- Import par glisser-déposer (fichiers et dossiers), bibliothèque avec vignettes et formes d'onde
- Montage multipiste : ciseaux, ajustement, aimantation, fondus, copier-coller, annulation illimitée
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

**Raccourcis** : Espace lecture · S couper · C ciseaux · V sélection · T titre · Suppr / Maj+Suppr supprimer / refermer le trou · N aimant · Ctrl+molette zoom · Alt+molette hauteur des pistes · Alt+clic un seul clip d'une paire image + son

**Prévu**
- 0.2 : images clés, effets, étalonnage, couleurs 10 bits et HDR, décodage par la carte graphique
- 0.3 : mode stream (scènes, capture d'écran, webcam, micro, RTMP)
- 0.4 et + : compositing (calques, masques, suivi, courbes d'animation)

## English

**What 0.1 does**: drag and drop import, multi-track editing (razor, trim, magnet, fades, unlimited undo), titles, direct manipulation in the preview, **Vulkan** rendering with CPU fallback, H.264 / H.265 / AV1 export through **NVENC, AMF, Quick Sync, VAAPI** or the CPU, projects up to **8K** and **120 fps** with automatic proxies, **compressed or lossless sound** (AAC, MP3, Opus, FLAC, ALAC, WAV, up to 32 bit / 384 kHz, bit-perfect 64-bit mixing), sound-only export, autosave and crash recovery.

**Planned**: keyframes, effects, grading, 10-bit and HDR colour (0.2), live streaming (0.3), compositing (0.4+).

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
| `src/render` | Vulkan compute compositor, CPU fallback, titles |
| `src/engine` | Playback (sound card is the clock), four-stage export pipeline |
| `src/ui` | Qt interface |
| `src/update` | Signed updates (Ed25519) |

Each thread works on an immutable snapshot of the project, so nothing has to lock while you edit.

## Crédits / Credits

**Luigi Laplace** ([@Luigi084](https://github.com/Luigi084)) : auteur du projet / project author.

Open-Movie-Cut s'appuie sur / is built on Qt, FFmpeg, Vulkan, miniaudio, Monocypher ([détails / details](THIRD_PARTY.md)).

## Licence

[GPL-3.0-or-later](LICENSE) © 2026 Luigi Laplace. Third-party software: [THIRD_PARTY.md](THIRD_PARTY.md).
