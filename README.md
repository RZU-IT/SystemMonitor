# SystemMonitor

Consulter les composants et les sondes exposées par Windows.

[Télécharger pour Windows](https://github.com/RZU-IT/SystemMonitor/releases/tag/v0.1.0-beta.1)

## Utilisation

Le relevé s’actualise toutes les trois secondes. Le bouton Actualiser force une mesure. Une température absente est signalée comme indisponible ; sa disponibilité dépend du matériel et des pilotes.

## Compiler

Installer GCC et windres dans MSYS2 UCRT64, puis les rendre accessibles dans PATH.

```sh
powershell -File build.ps1
```

## Validation

Bêta testée sur un PC Windows 11. Exécutable réel : sortie CPU/GPU/RAM, bouton Actualiser et traitement du minuteur.
Les six programmes ont également été ouverts puis fermés sur un bureau Windows isolé, sans basculer le bureau actif. Ce contrôle de démarrage ne remplace pas un test de chaque fonction sur d’autres PC.

Copyright 2026 RZU Informatique. Les dépendances conservent leurs licences respectives.
