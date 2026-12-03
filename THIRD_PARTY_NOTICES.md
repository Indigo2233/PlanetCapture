# Third-party notices

## ASTAP CLI and astrometric databases

The optional Windows astronomy package includes Han Kleijn's unmodified ASTAP CLI 2026.11.01 (Mozilla Public License 2.0). The binary distribution includes the license, provenance, original archive hashes and data credits in `bin/astap/`. The Gaia DR3 / Tycho-2 D80 and D05 databases are distributed separately from PlanetCapture's MIT-licensed source. [ASTAP CLI source](https://github.com/han-k59/astap/tree/main/command-line_version) · [Upstream star databases](https://sourceforge.net/projects/astap-program/files/star_databases/)

## OpenSSL

The authenticated preview HTTPS runtime bundles dynamically replaceable OpenSSL 3.5.7 libraries and the Qt OpenSSL TLS backend. OpenSSL is distributed under the Apache License 2.0; the package includes `licenses/OpenSSL-LICENSE.txt`. See https://www.openssl.org/ and https://www.openssl.org/source/. The existing locally installed Git-for-Windows runtime is used as the build's DLL source; users do not need a separate OpenSSL installation. No certificate private key is included in the package.

PlanetCapture can be built with the ZWO ASI Camera SDK. The SDK is not stored in this source tree; when enabled, its runtime DLL is copied from the locally installed official SDK.

PlanetCapture's Windows desktop build dynamically links Qt. The generated package keeps the Qt libraries as replaceable DLLs and includes the available Qt SBOM records. The distributor is responsible for selecting and complying with either a valid Qt commercial license or the applicable open-source license terms.

PlanetCapture embeds a compact derivative of the lunar entries in the USGS Astrogeology / International Astronomical Union Working Group for Planetary System Nomenclature Gazetteer of Planetary Nomenclature. Feature names, coordinates, dimensions, descriptions and locating geometries are attributed to that catalogue. See <https://planetarynames.wr.usgs.gov/Page/MOON/target> and <https://planetarynames.wr.usgs.gov/GIS_Downloads>. Gazetteer geometries are intended to locate named features and are not exact geologic-unit boundaries.

## Qt 6

Copyright (C) The Qt Company Ltd. and other contributors.

The current build uses Qt Core, GUI, Widgets, Network, Concurrent, Multimedia, MultimediaWidgets, and the SVG runtime plugin from Qt 6.8.3. Qt is available under commercial and open-source licensing options; the modules used here are dynamically linked. See the official [Qt licensing documentation](https://doc.qt.io/qt-6/licensing.html) and [Qt LGPL obligations](https://www.qt.io/development/open-source-lgpl-obligations). Before redistributing a package under LGPLv3, the distributor must provide the applicable license material, corresponding Qt source or a compliant written offer under the distributor's control, and preserve the user's ability to replace the Qt libraries. This notice is an engineering checklist, not legal advice.

## OpenCV 4.12.0

The Windows desktop application dynamically links the official OpenCV 4.12.0 runtime for lunar surface recognition (SIFT descriptors, geometric RANSAC and image decoding). OpenCV is distributed under the Apache License 2.0. The package includes `licenses/OpenCV-LICENSE.txt` and the official Windows runtime license bundle `licenses/OpenCV-runtime-LICENSE.txt`, including notices for its bundled image codecs and numerical libraries. Source and upstream attribution: <https://github.com/opencv/opencv/tree/4.12.0>.

## NASA Moon Phase and Libration data

PlanetCapture bundles NASA Goddard Scientific Visualization Studio's 2026 hourly Moon Phase and Libration metadata (`resources/mooninfo_2026.json`) as an offline fallback for the Dial-A-Moon API. NASA/SVS is the data and imagery source; source dataset: <https://svs.gsfc.nasa.gov/vis/a000000/a005500/a005587/mooninfo_2026.json>. Reference images are retrieved from NASA/SVS for the selected observation hour and cached locally. Annual data, exact-hour caches and fallback image resolution are identified in the application. No endorsement by NASA is implied.

## ZWO ASI Camera SDK

Copyright (c) 2015, ZWO Company. All rights reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
