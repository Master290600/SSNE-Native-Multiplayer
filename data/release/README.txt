SSNE-RECOOP-Native 1.2.8.9 · Multiplayer-Build 269 · Windows x64

Spiel installieren

1. Entpacke das komplette Paket in einen beschreibbaren Ordner, etwa C:\Spiele\SSNE. Verwende einen kurzen Pfad, damit auch vorbereitete Zusatzkarten Platz für ihre Dateinamen haben.
2. Öffne SSNE-RECOOP-Native.exe und wähle deine eigene europäische GameCube-Disc von Serious Sam: Next Encounter (G3BP9G, Revision 0). Das Spiel lässt sich auch aus einer unterstützten Dolphin-RVZ erstellen.
3. Wähle „Install Game“ bzw. „Build Game“. Der Launcher entpackt deine Disc-Daten und erstellt SSNE-Native-Game.exe mit dem Spielsymbol im selben Ordner wie der Launcher. Recompiler und Compiler sind im vollständigen Windows-Paket enthalten.
4. Doppelklicke auf SSNE-Native-Game.exe, um direkt zu spielen. Alternativ kannst du im Launcher auf „Play“ klicken. Den Netzwerk-Multiplayer findest du im Hauptmenü unter „Online“.

Für die Kartenbearbeitung und einen erneuten Build öffnest du SSNE-RECOOP-Native.exe. Behalte den Ordner Multiplayer mit seinen Laufzeitdateien zusammen mit dem Hauptordner.

Mit „Create desktop shortcut to game“ legst du eine Desktop-Verknüpfung an, die das Spiel direkt startet. Bei einer Neuinstallation entsteht sie nach dem erfolgreichen Build.

Die Windows-PAL-Fassung verwendet standardmäßig OpenGL. Öffne im Spiel mit F12 die Einstellungen, wähle unter „Grafik“ beim Renderer „Vulkan (experimentell)“ und starte das Spiel neu. Die Auswahl gilt auch beim Start über die Desktop-Verknüpfung. Der Ordner Vulkan gehört neben die Spiel-EXE und enthält Mesa Zink.

Eine vorhandene Installation aktualisieren

Schließe das Spiel und öffne den Launcher. Bestätige das angebotene Update auf 1.2.8.9. Der Launcher startet dabei neu. Wähle „Update Game“, falls der Launcher anschließend zum Neubau auffordert. In RecompLauncher kannst du Easy Setup erneut starten. Deine Spielstände und Einstellungen bleiben dabei erhalten. Dieser Build verwendet Multiplayer-Protokoll 72. Aktualisiere alle Teilnehmer einer Online-Runde auf dieselbe Version.

Granaten-Pickups

Beim Setup werden 300 Handgranaten-Pickups in 38 lokal entpackte PAL-Kampagnenkarten eingetragen. Der Launcher sichert die Karten vor der Änderung. Nutze unter Gameplay Extras die Option für Handgranaten.

Extended-Kampagne

Die Levelauswahl bietet die Kategorie Extended mit zehn Lost Levels. Pro Profil schaltet jeder Abschluss das nächste Level frei.

Optionale PS2-Karten und Skins

Wähle im Launcher **Select PS2 PAL ISO** und öffne deine eigene PAL-ISO von Serious Sam: Next Encounter (SLES-52450). Mit **Build Game** oder **Update Game** konvertiert der Launcher 15 Mehrspieler-Karten, sechs Spieler-Skins und die zugehörigen Menügrafiken direkt aus deiner ISO auf deinem PC.

Für eine Installation mit GameCube-Inhalten entferne den Haken bei **Include PS2 maps and skins** und wähle erneut **Build Game** beziehungsweise **Update Game**. Der Launcher stellt die gesicherten GameCube-Dateien wieder her. Verwende im Koop dieselbe Spielversion und dieselbe PS2-Einstellung.

Map Editor – Alpha

Den Karteneditor öffnest du im Launcher über „Map Editor“. Die Anleitung findest du unter source/docs/MAP-EDITOR.md.

Bekannte Probleme

Bei den Bots und im Spielmodus Survival können derzeit noch Fehler auftreten.

RecompLauncher and optional PAL HD pack

Use Easy Setup with your own PAL GameCube disc image. The PS2 ISO and PAL HD pack are optional.
To install HD in RecompLauncher, enable the PAL HD download under the Easy Setup options.
The standalone launcher offers the same optional download. The launcher downloads the shared PAL HD pack from the v1.2.8.7 release.
An existing PAL HD installation can be reused. Use F12 > HD to select
HD textures, HD weapons and HD hands. Model changes apply after restarting the game.
