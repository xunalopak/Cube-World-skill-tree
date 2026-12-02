# Cube World Alpha Skill Tree Mod

Deux branches pour chacune des quatre classes d’origine, huit sorts actifs au niveau 5 et leurs améliorations au niveau 10. Les choix sont enregistrés par personnage.

Le mod cible `Cube.exe` Alpha 0.1.1 en 32 bits. Utiliser une installation du jeu pour préparer une copie de test. Le script vérifie le SHA‑256 de l’exécutable et le chargeur contrôle les instructions de raccordement au démarrage.

## Jouer dans la copie de test

Après avoir préparé la copie de test, lancer le jeu depuis le dépôt. Si une DLL a été recompilée depuis le dernier lancement, le lanceur l’installe dans la copie de test avant d’ouvrir le jeu.

```bash
./lancer-test.sh
```

Lancer une partie solo avec un des personnages précréés, puis choisir le monde **Entrainement**. Les profils **N5** servent à tester les sorts de base. Les profils **N10** activent aussi leurs améliorations. Le guerrier a une épée, un bouclier et la spécialisation défensive.

| Touche | Action |
| --- | --- |
| F8 | Ouvrir ou fermer l’arbre. |
| F9 | Choisir le premier sort à partir du niveau 5. |
| F10 | Choisir le second sort à partir du niveau 5. |
| F11 | Réinitialiser le choix près d’un marchand en ville, depuis l’arbre. |
| F7 | Lancer le sort choisi quand l’arbre est fermé. Le temps de recharge s’affiche en bas de l’écran. |

La DLL s’appuie sur les entités et les impacts du jeu. Les effets visuels sont dessinés avec les voxels du moteur. La Bannière marque son périmètre au sol, les racines remontent autour des ennemis piégés et le Prisme dessine un cristal autour de la cible protégée.

Viser un adversaire aide pour le Pas de l’ombre, le Tir perforant et l’Arc électrique. Le Prisme peut cibler le compagnon lorsqu’il est à portée. Les sorts de combat sont activés en solo.

## Recompiler et installer sous Wine

Depuis ce dossier, avec `clang`, `lld-link`, les en-têtes et bibliothèques d’importation de Wine en 32 bits, Python 3 et `flock` disponibles.

```bash
./build.sh
./preparer-test.sh "/chemin/vers/Cube World Alpha"
./lancer-test.sh
```

`build.sh` produit `build/ArbreAlpha.dll`. Il accepte `WINE_INCLUDE_DIR` et `WINE_PE32_LIB_DIR` si Wine est installé ailleurs. `preparer-test.sh` installe la DLL sous le nom `dinput8.dll` dans `copie-test`. Au chargement, elle transmet les appels DirectInput à la DLL système de Wine. Pour une installation manuelle, placer cette DLL à côté de la **copie** de `Cube.exe` et lancer le jeu avec `WINEDLLOVERRIDES='dinput8=n,b;mscoree,mshtml='`. La branche de chaque personnage est dans un fichier `Save/ArbreAlpha-*.txt` du dossier de jeu où il a été choisi. La copie de test utilise ses propres sauvegardes et son propre préfixe Wine.

## Vérifier les effets

Le test hors jeu compile la logique des sorts avec des entités et des appels au moteur simulés.

```bash
cc -std=c17 -O2 -Wall -Wextra -Werror verification-combat.c -lm -o /tmp/cw-alpha-verification
/tmp/cw-alpha-verification
```

Pour une première validation dans la copie, prendre **Guerrier N5**. En solo, ouvrir F8, choisir F9, refermer F8, bloquer une attaque puis appuyer sur F7 dans les deux secondes. L’ennemi doit être repoussé et subir un impact. Rouvrir le jeu avec le même personnage pour vérifier que Riposte est toujours sélectionnée. À proximité d’un marchand, F11 permet de choisir ensuite Bannière.

Pour les autres sorts, vérifier que Pas de l’ombre se déplace derrière la cible et respecte les obstacles, que Poudre interrompt une attaque, que Tir perforant touche plusieurs ennemis alignés, que le piège se déclenche au passage d’un ennemi, que l’Arc rebondit, et que le Prisme absorbe des dégâts. Le menu indique l’effet supplémentaire de chaque sort au niveau 10.

Chaque lancement produit un journal dans `copie-test/journaux`. Il consigne le chargement du mod, l’ouverture du menu, la branche enregistrée et les sorts lancés. Les effets observés en combat apparaissent aussi, par exemple les dégâts infligés, l’étourdissement, le déclenchement du piège ou l’absorption par le prisme. Le terminal indique le chemin du journal.

Références pour vérifier les dispositions des données Alpha et les conventions d’appel. [Relevé des adresses de Cube.exe](https://github.com/qad3n/cube-alpha-decomp) · [SDK Qube pour ce SHA-256](https://github.com/Exile720/CubeWorld-Mods/tree/main/external/Qube-Loader) · [Format des personnages et mondes](https://github.com/voximity/cw-decomp/blob/main/crates/cw-client/src/persist.rs)
# Cube-World-skill-tree
# Cube-World-skill-tree
# Cube-World-skill-tree
# Cube-World-skill-tree
