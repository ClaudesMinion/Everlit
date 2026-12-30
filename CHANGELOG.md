# Changelog

## 1.0-beta1

The first release that needs no terminal: one file to download and open.

- **Setup inside the app:** it checks the graphics card and Mesa, finds NVIDIA's file in your Steam games, makes the network's weights from it and builds the shaders for your screen
- **Update** by opening a newer AppImage. Settings, weights and learned games stay
- **Remove Everlit** on the General page. Every game's own files go back first
- **Report** on the General page: a text file about your card, driver, settings and the last game, which you read before it is saved. Nothing is sent
- **New games start with Highlights on** and with **Protect HUD on Text**. Games you already have keep their settings
- **Protect HUD** has three positions: Off, Text and All
- **Game data is a switch**, per game, in the app and on the menu's Performance page. A trial, off by default. `EVERLIT_GAME_DATA` still works and goes first
- Red Dead Redemption, Gears of War: E-Day and Assassin's Creed Black Flag Resynced come with their game data already learned
- The version is shown in the app, the menu and the log

Coming from a source install: open the AppImage. It takes over the installation and keeps your settings and weights.
