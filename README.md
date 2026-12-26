# Goggles 3 VR

**Deutsch** · [English](#english)

Macht die **DJI Goggles 3** zum Headset für **SteamVR**: echtes 3D mit 1280 × 720 pro Auge bei 60 Bildern
pro Sekunde und Kopfbewegung. Gebaut für den Helikopter-Simulator HELI-X.

> **Beta.** Läuft mit HELI-X VR auf den Goggles 3, getestet mit einer NVIDIA RTX 5070 Ti unter Windows.
> Andere Grafikkarten und Spiele sind noch nicht getestet. Rückmeldungen gern unter *Issues*.

![Das Fenster „Goggles 3 VR“ mit HELI-X: ein Helikopter auf dem Flugplatz, links das Bild für das linke, rechts für das rechte Auge](docs/heli-x.png)

*HELI-X VR auf den Goggles 3: Jedes Auge bekommt sein eigenes Bild. Das Fenster am PC zeigt beide.*

## Voraussetzungen

- Windows-PC mit SteamVR sowie Chrome oder Edge
- Goggles 3 mit [tinkerglass](https://github.com/tinkerglass-org/tinkerglass) **0.5.0-dev** und dem Mod „PC Display“.
  tinkerglass 0.4.0 geht nicht, es spricht ein älteres Protokoll.
- USB-C-Kabel

## Installieren

1. Unter **Releases** `Goggles3-VR.zip` herunterladen und vollständig entpacken.
2. `Goggles3-3D-Test.html` in Chrome öffnen und prüfen, ob die Brille 3D zeigt.
3. SteamVR beenden und `Installieren.cmd` doppelklicken. Die Dateien sind nicht signiert, Windows kann davor warnen.
4. Brille anschließen und das Spiel starten, bei HELI-X über **HELI-X_VR**. Es öffnet sich das Fenster „Goggles 3 VR“.
   Beim ersten Mal dort auf **Brille verbinden** klicken.

`Entfernen.cmd` macht alles rückgängig. Einstellungen und Hilfe bei Problemen stehen in `LIESMICH.txt`.

## Bedienen

OK an der Brille zentriert den Blick.

Das SteamVR-Menü bedienst du ohne VR-Controller, mit Blick und Tastatur:

| Was | Taste am PC | Knopf im Fenster „Goggles 3 VR“ |
|---|---|---|
| Eintrag auswählen | ansehen, bis der blaue Punkt darauf liegt, dann **Rollen** (Scroll Lock) | „Im Menü auswählen“, drückt nach 3 Sekunden |
| Menü öffnen oder schließen | **Pause** | „Menü auf / zu“ |

„Spiel fortsetzen“ führt zurück ins Spiel. Reagiert der erste Druck auf **Rollen** nicht, noch einmal drücken.

Reißt die Verbindung zur Brille ab, verbindet sich das Fenster von selbst neu. Klappt das nicht: USB-Kabel abziehen,
5 Sekunden warten und wieder anstecken.

## So funktioniert es

```
Spiel ─► SteamVR ─► Treiber (driver/) ─► Fenster (page/) ═ USB ═► PC Display ─► linkes und rechtes Display
                       ▲                        │
                       └──── Kopfbewegung ◄─────┘
```

Der Treiber nimmt die Bilder beider Augen von SteamVR, rechnet sie auf der Grafikkarte zusammen und gibt sie an ein
Browserfenster auf demselben PC (nur `127.0.0.1`). Das kodiert sie in Hardware und sendet sie per WebUSB.

## Selbst bauen (Linux oder WSL, Ubuntu 24.04)

```sh
sudo apt install g++-mingw-w64-x86-64-posix wine64 wine xvfb zip     # dazu Node 24 und pnpm
git clone https://github.com/tinkerglass-org/tinkerglass && git -C tinkerglass checkout $(cat TINKERGLASS)
(cd tinkerglass && pnpm install --frozen-lockfile)
npm ci && node build-pages.mjs tinkerglass
sh driver/build.sh && sh driver/build.sh test && sh test/run.sh
sh make-package.sh                                                  # dist/Goggles3-VR.zip
```

Veröffentlichen: `version` in `package.json` erhöhen, committen, dann `git tag v<Version>` und
`git push origin v<Version>`.

## Lizenz

AGPL-3.0-or-later, Bestandteile in [NOTICE](NOTICE). Experimentell, nicht von DJI, Valve oder HELI-X.
**Nur für Simulatoren, nie beim echten Fliegen.**

---

<a id="english"></a>

# Goggles 3 VR (English)

[Deutsch](#goggles-3-vr) · **English**

Turns the **DJI Goggles 3** into a headset for **SteamVR**: real 3D with 1280 × 720 per eye at 60 frames per second,
and head tracking. Made for the helicopter simulator HELI-X.

> **Beta.** Works with HELI-X VR on the Goggles 3, tested with an NVIDIA RTX 5070 Ti on Windows.
> Other graphics cards and games are untested. Feedback is welcome under *Issues*.

The program and its buttons are in German; the English meaning is given in brackets.

## Requirements

- Windows PC with SteamVR and Chrome or Edge
- Goggles 3 with [tinkerglass](https://github.com/tinkerglass-org/tinkerglass) **0.5.0-dev** and its “PC Display” mod.
  tinkerglass 0.4.0 does not work, it speaks an older protocol.
- USB-C cable

## Install

1. Download `Goggles3-VR.zip` from **Releases** and unpack it completely.
2. Open `Goggles3-3D-Test.html` in Chrome and check that the goggles show 3D.
3. Close SteamVR and double-click `Installieren.cmd` (install). The files are not signed, so Windows may show a warning.
4. Connect the goggles and start the game, for HELI-X with **HELI-X_VR**. The window “Goggles 3 VR” opens.
   The first time, click **Brille verbinden** (connect goggles) there.

`Entfernen.cmd` (remove) undoes everything. Close SteamVR first.

## Use

OK on the goggles centers the view. The window “Goggles 3 VR” may stay behind the game, but must not be closed.

You use the SteamVR menu without VR controllers, with your gaze and the keyboard:

| What | Key on the PC | Button in the window “Goggles 3 VR” |
|---|---|---|
| Select an entry | look at it until the blue dot is on it, then press **Scroll Lock** | “Im Menü auswählen” (select in menu), presses after 3 seconds |
| Open or close the menu | **Pause** | “Menü auf / zu” (menu open / close) |

“Resume game” takes you back to the game. If the first press of **Scroll Lock** does nothing, press it again.

## Settings

If the picture lags behind when you turn your head, raise **Vorausschau** (prediction) in the window. If it overshoots
or jitters, lower it. The other settings are in
`%LOCALAPPDATA%\Goggles3VR\goggles3\resources\settings\default.vrsettings`; close SteamVR before you change them:
`fovDiagonal` (field of view in degrees), `ipdMeters` (distance between the eyes), `eyeHeight` (eye height) and
`openWindow` (open the window automatically).

## Troubleshooting

- **The connection to the goggles drops:** the window reconnects by itself. If it cannot, unplug the USB cable, wait
  5 seconds and plug it in again.
- **SteamVR blocks the add-on or starts in safe mode:** in the SteamVR settings under Startup / Shutdown, open the
  add-on management, enable `goggles3` and restart SteamVR.
- **Another VR headset on the same PC:** unplug it first.
- **Reporting a problem:** copy the log from the window and add the lines with `goggles3` from
  `<Steam>\logs\vrserver.txt`.

## How it works

```
Game ─► SteamVR ─► driver (driver/) ─► window (page/) ═ USB ═► PC Display ─► left and right display
                       ▲                      │
                       └─── head tracking ◄───┘
```

The driver takes the pictures for both eyes from SteamVR, joins them on the graphics card and hands them to a browser
window on the same PC (only `127.0.0.1`). The window encodes them in hardware and sends them over WebUSB.

## Build it yourself (Linux or WSL, Ubuntu 24.04)

Use the commands under [Selbst bauen](#selbst-bauen-linux-oder-wsl-ubuntu-2404). You also need Node 24 and pnpm.
To publish, raise `version` in `package.json`, commit, then run `git tag v<version>` and `git push origin v<version>`.

## License

AGPL-3.0-or-later, components in [NOTICE](NOTICE). Experimental, not from DJI, Valve or HELI-X.
**For simulators only, never for real flying.**
