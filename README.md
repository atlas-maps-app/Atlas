# Atlas

A maps app that pushes past what a maps app can be. Native Android, built on OpenStreetMap and open data, drawn by its own map engine, and offline from the start.

## The idea

Atlas goes past the best maps apps of today, built on OpenStreetMap and open data as a native Android app that is optimised and efficient, from the best open-source projects there are or from our own.

- **Minimalist and intuitive, yet powerful in every direction.** Symbols, shapes and real things carry the meaning, and text appears only where it must. Skeuomorphism is used where it adds value: a brass compass on the water, a battery gauge at the charger, a clock dial for opening hours, a menu card for restaurants.
- **Everything offline**, with open-source routing and voice directions good enough that you never look at the screen, whether you cycle, sail or drive a truck.
- **Places:** restaurant discovery with several rating providers and what is rising. Brands with their logos and every branch a tap away. Charging, and charging routes.
- **For OpenStreetMap power users,** complex searches made easy: any tags, a radius, one thing with another nearby.

Rethought first, compared later.

## Try it

The first alphas are on the [releases page](https://github.com/atlas-maps-app/Atlas/releases). Atlas needs Android 10 or newer. To install, download the APK on the phone, open it, and allow your browser to install apps. The alphas are debug builds signed with Atlas's release key, so each one installs over the one before.

**Alpha 1** has:
- the map: Atlas's own engine draws the real city in 3D, with the light of the day
- every gesture
- the Map home with weather, the categories and search

The rest of the screens are arriving alpha by alpha.

## How it is made

- **The map engine is our own**, built from the ground up: a C++23 core on Vulkan that draws the map from Atlas's own vector tiles every frame the camera moves. Its look starts from the Python renderer in `render/`:
  - buildings with the roofs and colours of their place's building tradition
  - canals, quays, streets and trees
  - the sun's light and shadows
  - labels placed without collisions

  `ENGINE.md` says how it works and what is left. Until it is finished, the alphas draw the map with the renderer's Kotlin port on Android's Canvas. Once it is finished, the renderer is retired.
- **Map data** is OpenStreetMap, kept as Atlas's own region packs: every element with its tags and geometry. A pack comes with the app, from a region published here (with a full-tag place database), or is built on the phone from Overpass wherever none reaches, and rebuilt when it grows old. The map and every feature read the same packs: places, addresses, street names and bridges. Where no pack reaches, they ask Overpass online (four servers).
- **Routing** is BRouter, running inside the app on its worldwide offline data. Atlas adds:
  - its own checks for truck and boat limits
  - a water router
  - an EV charging planner
- **Guidance** is our own. Timing is per mode; instructions use landmarks and are phrased in many languages; earcons and haptic patterns tell left from right; an "ears only" mode guides you without the map.
- **Search** runs on the phone over names, tags and brands, typo-tolerant, in many languages. It has a query language for any tags and "A within 200 m of B".
- **Symbols** are Atlas's own, drawn for its screens. They are backed by the OpenStreetMap presets of the iD editor, the name-suggestion-index's brands, and Maki and Temaki.

The screens were designed first as boards, each a phone screen, fed by real open data and drawn on the engine. The boards are the app's specification, and the app takes their elements (icons, symbols, colours, shapes) directly from them. The boards themselves are the designer's working space and are not part of this repository.

## What is where

| Folder | What it holds |
|---|---|
| `app/` | The Android app. `app/ideas.md` holds the ideas, and `app/android/` the Kotlin and Compose project (its README has the modules and how to build) |
| `ENGINE.md` | The map engine: what it is, how it works, and what is left |
| `render/`, `fetch/`, `data/` | The Python renderer the engine's look starts from, the data fetchers, and what they fetched. `render/README.md` covers the renderer, the pipelines and the data |
| `reviews/` | Mangrove reviews, a small Python package |
| `.github/workflows/` | Build and test on every push, an emulator run of every screen, releases, and the offline packs |

## Build

```
cd app/android
./gradlew test testDebugUnitTest     # every module's tests, on real data
./gradlew assembleDebug              # app/build/outputs/apk/debug/app-debug.apk
```

It needs JDK 17 and the Android SDK (platform 37); the Gradle wrapper fetches the rest. `app/android/README.md` has the details.

## Licence

Atlas is free software, under the GNU General Public License, version 3 only. `LICENSE` is the licence's text, as the Free Software Foundation publishes it. Anyone may use Atlas, change it and share it, changed or not, under that licence.

Copyright (c) 2026 atlas-maps-app

Atlas comes with no warranty, as far as the law allows (sections 15 and 16 of the licence).

Up to the commit that put the GNU General Public License in `LICENSE`, Atlas was published under the MIT License. What is Atlas's own in the repository's history before that commit, and in every release tagged before it, stays under the MIT License.

Those earlier versions also held code of other projects without its authors' notices. Some of it was never under the MIT License: the packer's port of Overpass API's code (GNU Affero GPL), there since 28 Oct 2026, and code derived from WebKit's filters (GNU LGPL): lines of the core's blur since 20 Oct 2026 and of its ripple since 25 Oct 2026, and files in the repository from 14 Oct to 16 Nov 2026. The rest was under licences that ask for a notice: the W3C's reference code for feTurbulence, and lines from libc++, Skia, WebKit and Android's text library. All of it was and is under its authors' licences; what is still in the tree is named in its module's `LICENSES.md`.

Bundled libraries, fonts and data keep their own licences. Each module's `LICENSES.md` lists them, and the app shows them under About & licences. Data keeps the terms of its sources:
- Map data © OpenStreetMap contributors, under the ODbL.
- Routing data is BRouter's, from OpenStreetMap.
- The other open datasets carry their own open licences: PDOK, Open-Meteo, Wikidata, NDW, OVapi and Open Food Facts.

One of Atlas's own files is under another licence: `app/android/packer/src/main/kotlin/app/atlas/packer/windows/OverpassBox.kt` is ported from Overpass API and is under the GNU Affero General Public License, version 3 or any later version, as Overpass API is. It is part of the packer, the tool that makes the map packs, and not of the app.
