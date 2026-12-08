# Third-party notices

tinyquery is MIT-licensed. Its engine (`src/core`) has no third-party dependencies. The app and tests use:

| Component | Use | Licence |
|---|---|---|
| [Material Color Utilities](https://github.com/material-foundation/material-color-utilities) (Google LLC) | Ported to C++ in `src/kit/theme/mcu.*` | Apache License 2.0 |
| [Fluent UI System Icons](https://github.com/microsoft/fluentui-system-icons) (Microsoft) | Icon path data in `src/kit/ui/Icons.h` | MIT |
| [Qt 6](https://www.qt.io/) (Widgets, Svg, Test) | Desktop UI | LGPL v3, dynamically linked |
| [GoogleTest](https://github.com/google/googletest) | Unit tests (not shipped) | BSD 3-Clause |
| [sqllogictest](https://sqlite.org/sqllogictest) (D. Richard Hipp) | `tests/slt/select1-5.test` are copied from SQLite's suite | Public domain / MIT (author's choice of licences) |

The files `src/kit/theme/mcu.h` and `src/kit/theme/mcu.cpp` are a derivative of Material Color Utilities and keep the
original Apache-2.0 notice in their headers. Qt is used as unmodified shared libraries (DLLs), so you can replace them with
your own build of Qt. The Qt source code is available from https://download.qt.io/.
