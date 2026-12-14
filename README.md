# Luigi's Mansion Recompiled

**Discord:** news, help and bug reports for all my projects: https://discord.gg/fjvfqwpNtQ

**No game data is included.** On first start the game asks for your own disc image (ISO, RVZ and or an extracted game folder) of the USA release (GLME01) and/or the European release (GLMP01). It is recommended to use both the USA and PAL versions of the game to experience every feature available in this port. Once the games are selected, it then builds the game for your PC with the bundled compiler, which takes about 20 to 60 seconds on a decent PC.


## Features
- **Any resolution, widescreen and ultrawide:** Hor+, with HUD elements anchored to the screen edges and widescreen fixes for full-screen scenes.
- **High frame rates:** game logic stays at the original 30 updates per second, and the frames in between are interpolated from source-tagged objects. Frame rate goes up to 320 fps, with "Match display refresh rate" and VRR/G-SYNC aware pacing. "Original" keeps the console's 30 fps.
- **Accurate GameCube rendering:** Better than Dolphin. EFB copies including copy-to-RAM, depth textures, real-time shadows, indirect effects, 6-bit blending and copy filters. A shader precache prepares everything before the game starts, so there are no compile stutters.
- **Optional Enhanced lighting:** per-pixel and colored lights, soft shadows, a realistic flashlight beam, bloom and ghosts cast a glowing light.
- **The European Hidden Mansion,** including its boss changes. With both discs, E. Gadd's lab offers the USA and the European Hidden Mansion.
- **Restored unused content,** all off by default: Toggles to re-enable various cut content, a model viewer, warps to unused rooms and more.
- **Options for EVERYTHING:** an F1 options menu for everything, difficulty settings, fun tweaks and toggles, rendering options, etc

## Known issues
- The 2-player mode (Unused content) is unfinished. The plan is to finish it soon, but for now it's mostly in the state it was left in in the original code.

## Prototype en ligne

Sous Windows, ouvrez **Lancer-Jeu.bat** depuis l’Explorateur. Le lanceur permet d’héberger, de rejoindre avec l’IPv4 de l’hôte et de jouer en solo. Le multiplicateur se trouve sous **Options de partie**. Dans **Personnage**, choisissez la couleur de la casquette et du haut, avec un aperçu et la possibilité de saisir une teinte hexadécimale. Dans **Réglages**, choisissez la langue du lanceur (français ou anglais) et celle des nouvelles sauvegardes PAL. La langue d’une sauvegarde existante se règle dans les options du jeu.

Pour accéder au menu console et aux modes de test, lancez `Lancer-Jeu.bat -Mode Menu`.

| Mode | Utilisation |
| --- | --- |
| Rejoindre | Saisissez l’IPv4 de l’hôte, votre pseudo et le multiplicateur convenu. |
| Héberger et jouer | Le script lance le relais sur UDP 27621 et ouvre le jeu. Le relais s’arrête quand vous quittez le jeu. |
| Tester le bot | Le script lance le jeu avec un faux Luigi qui tourne dans la pièce. |
| Rejouer ses mouvements avec le bot | Le faux Luigi rejoue vos déplacements avec deux secondes de retard. |
| Jouer en solo | Le script ouvre le jeu en mode solo. |
| Tester les fantômes élites en solo | Profil de test dédié. Petits fantômes ×4 et chance d’élite de 50 % sur la version PAL. Les élites tirent une couleur parmi les 20 de Wind Waker Online, dont blanc, argent, gris foncé et obsidienne. |

**Lancer-Serveur.bat** ouvre uniquement le relais. Dans ce cas, l’hôte peut choisir **Rejoindre** avec l’adresse `127.0.0.1` et son partenaire saisit l’IPv4 locale de l’hôte. Fermez le relais avec **Ctrl+C**.

Pour essayer les deux fenêtres sur le même PC, choisissez **Héberger et jouer** puis ouvrez une seconde fois **Lancer-Jeu.bat** et rejoignez `127.0.0.1`. Cette seconde instance a son propre profil. Les fenêtres restent actives quand vous passez de l’une à l’autre. Le terminal de l’hôte indique la carte et la pièce de chaque joueur. Retrouvez-vous dans la même pièce pour voir les deux Luigi.

Le PC qui lance le relais ou le bot doit avoir Python 3. Mettez le jeu et le relais à jour ensemble. Les deux joueurs utilisent la même version. L’hôte choisit le multiplicateur dans le lanceur. L’invité récupère automatiquement la valeur au moment de rejoindre. Les valeurs 1 à 4 règlent le nombre de placements de deux espèces ordinaires dans le manoir. La valeur par défaut est 1. Les fantômes portraits et les boss sont exclus. En ligne, les petits fantômes des espèces compatibles ont 5 % de chances d’être élites.

En PAL, les pièces, billets et trésors ramassés dans le manoir par un joueur sont aussi crédités à son partenaire connecté, même dans une autre pièce. Les pertes de pièces restent propres au joueur touché. Les gains sont inscrits dans la sauvegarde de chacun par le jeu, au moment où il sauvegarde.

Le radar du mod indique la direction du partenaire sur la même carte. Ouvrez la carte du Game Boy Horror avec **Y** pour y voir sa tête de Luigi et son pseudo. Son modèle et son pseudo apparaissent dans la même pièce.

Sur la version PAL, le relais identifie les petits fantômes placés par leur ligne dans la carte et les fantômes générés par leur générateur et leur ordre d’apparition. Les rencontres scriptées comme celle de l’Antichambre identifient les fantômes par espèce et par ordre d’apparition dans la pièce. Le relais partage les PV, la position, l’orientation sur les trois axes, la visibilité, l’animation et la cible des petits fantômes. Il donne la priorité au joueur qui aspire le fantôme et augmente les dégâts d’aspiration quand les deux joueurs tirent le même petit fantôme. La récompense va au premier joueur qui termine la capture. L’autre joueur rejoue la fin de capture et reçoit les événements de lampe et d’éléments dans la pièce. Les PV et la position des fantômes portraits et des boss sont partagés lorsque leurs phases natives coïncident. Dans l’arène de Chauncey, le relais partage aussi les transitions du cycle d’attaque courant et le déroulement des salves de ballons. Chaque console joue l’animation et crée les ballons avec le moteur du jeu. Sur PAL, le relais partage aussi les transitions des cycles d’attaque de Bogmire, Boolossus et du Roi Boo. Boolossus rejoue sa séparation en Boos et Bowser rejoue ses lancers de bombes avec le moteur du jeu. Les résultats des combats passent par le drapeau de victoire du jeu.

En PAL, lorsque l’un des joueurs fouille ou aspire un meuble qui contient de l’argent, l’autre voit la réaction du meuble. Si les deux joueurs fouillent le même meuble, le relais n’accorde le butin qu’à la première demande reçue. Le meuble reste fouillé pendant la partie, même si vous quittez la pièce puis y revenez. Les vases de couloir se brisent sur les deux jeux au déclenchement de leur interaction. Le contenu tiré par le jeu ne tombe que chez le joueur désigné par le relais. Certaines animations scriptées du mobilier sont aussi rejouées sur les deux jeux. Mettez les deux jeux et le relais à jour pour utiliser ces fonctions.

En hébergeant, donnez un nom à la partie pour enregistrer les pièces éclairées, les états des coffres, les clés, les captures, les victoires et les interactions du décor partagées. Réutilisez ce nom sur le même PC pour reprendre la session. Le champ vide lance une partie temporaire. Avec le serveur seul, utilisez `Lancer-Serveur.bat -Session mon-manoir`. La sauvegarde en ligne complète les cartes mémoire des joueurs. Si le relais reste ouvert et que les deux joueurs reviennent dans la minute suivant leur déconnexion, les petits fantômes actifs gardent leurs PV et leur position. Une aspiration interrompue et les combats de boss reprennent depuis leur logique normale. Après ce délai, les résultats enregistrés d’une partie nommée restent disponibles.

En ligne, appuyez sur **START** (Entrée au clavier par défaut) pour accélérer une cinématique et exécuter ses transitions. Les choix et confirmations de sauvegarde restent interactifs.

Dans le prototype en ligne, ouvrez **F1 > Enhancements > Silly > Luigi’s clothes**. Activez **Cap and shirt**, puis choisissez une teinte pour le tissu vert de la casquette et du haut. Le faux Luigi utilise la même palette locale.
