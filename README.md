# Goggles 3 VR

Macht die **DJI Goggles 3** zum Headset für **SteamVR**: echtes 3D mit 1280 × 720 pro Auge bei 60 Bildern
pro Sekunde und Kopfbewegung. Gebaut für den Helikopter-Simulator HELI-X.

> **Beta.** Läuft mit HELI-X VR auf den Goggles 3, getestet mit einer NVIDIA RTX 5070 Ti unter Windows.
> Andere Grafikkarten und Spiele sind noch nicht getestet. Rückmeldungen gern unter *Issues*.

![Das Fenster mit einem Testbild](docs/fenster.png)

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

OK an der Brille zentriert den Blick. `Entfernen.cmd` macht alles rückgängig. Einstellungen und Hilfe bei Problemen
stehen in `LIESMICH.txt`.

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

## In English

SteamVR driver that turns the DJI Goggles 3 into a stereo headset (1280 × 720 per eye, 60 Hz, head tracking) through
tinkerglass 0.5.0-dev and its PC Display mod. Download `Goggles3-VR.zip` from **Releases**, unpack it, close SteamVR and
run `Installieren.cmd` (install); `Entfernen.cmd` removes it. Beta: tested with HELI-X VR
on an NVIDIA RTX 5070 Ti; other graphics cards and games are untested.

## Lizenz

AGPL-3.0-or-later, Bestandteile in [NOTICE](NOTICE). Experimentell, nicht von DJI, Valve oder HELI-X.
**Nur für Simulatoren, nie beim echten Fliegen.**
