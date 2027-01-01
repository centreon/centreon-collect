# Timeperiods — bibliothèque partagée `common/timeperiods`

## Sommaire

  - [1. Contexte et objectif](#1-contexte-et-objectif)
  - [2. Le concept de timeperiod](#2-le-concept-de-timeperiod)
  - [3. Le code d'origine](#3-le-code-dorigine)
  - [4. Choix d'implémentation](#4-choix-dimplémentation)
  - [5. La bibliothèque](#5-la-bibliothèque)
  - [6. Les consommateurs](#6-les-consommateurs)
  - [7. Différences de comportement avec l'ancien code](#7-différences-de-comportement-avec-lancien-code)
  - [8. Performances](#8-performances)
  - [9. Tests](#9-tests)
  - [10. Limites connues](#10-limites-connues)

## 1. Contexte et objectif

Le calcul des *timeperiods* (plages horaires de supervision et de notification) existait en deux exemplaires : celui d'`Engine` (`common/timeperiod_utils`, partagé avec l'agent) et celui de BAM (`broker/core/src/time/`). Les deux reposaient sur `struct tm`, `mktime` et `localtime_r`, et changeaient de fuseau horaire en modifiant l'environnement du processus (`setenv("TZ")` puis `tzset()`).

Ce travail les remplace par une seule bibliothèque, `common/timeperiods`, sans état global, utilisée par `Engine` et par BAM, et utilisable depuis plusieurs threads, donc aussi dans `Broker`.

## 2. Le concept de timeperiod

Une timeperiod n'est pas un intervalle mais un **moteur de récurrence**. Elle décrit un motif qui se répète :

- des plages par jour de semaine (`monday 09:00-17:00`) ;
- des exceptions (*dateranges*) : date du calendrier (`2026-12-25`), date de chaque année (`december 25`), jour de chaque mois (`day 15`, `day -1` pour le dernier), jour de semaine du mois (`monday 3`, « le 3ᵉ lundi »), éventuellement par intervalles (`day 1 - 15 / 5`, « un jour sur cinq ») ;
- des exclusions : une timeperiod en exclut d'autres.

Une plage vide (`00:00-00:00`) ne couvre aucun instant : en exception, c'est la façon habituelle de déclarer un jour férié.

Les exceptions ont une priorité : la première catégorie d'exception qui couvre un jour remplace les plages de la semaine pour ce jour.

Les deux opérations clés sont `get_next_valid_time` (à partir d'un instant, le prochain instant couvert) et `get_next_invalid_time` (le prochain instant non couvert). `check_time_against_period` et `duration_intersect` (la durée couverte dans un intervalle, pour BAM) en découlent.

Aucune bibliothèque de dates ne fournit ce modèle. Elles savent convertir une date civile en instant dans un fuseau, ou avancer d'un jour ou d'un mois, mais pas répondre à « quel est le prochain instant couvert par ces règles ? ». Quel que soit le choix, le moteur de récurrence reste du code maison, et seules les primitives de calendrier et de fuseau changent.

## 3. Le code d'origine

- **`Engine` et l'agent** : `common/timeperiod_utils.cc` (~620 lignes) calcule directement sur la configuration protobuf. `Engine` posait le fuseau de l'hôte ou du service par `timezone_manager` / `timezone_locker` (`setenv("TZ")` + `tzset()`) autour de chaque calcul.
- **BAM** : `broker/core/src/time/` (~2 000 lignes, plus `timezone_manager` et `timezone_locker` propres à `Broker`). Il n'évaluait que les plages de la semaine : les exceptions et les exclusions des timeperiods BAM étaient ignorées.
- L'heure d'été était traitée à la main (`tm_isdst = -1` puis renormalisation après `mktime`).
- Modifier `TZ` est un effet de bord global au processus et n'est pas sûr entre threads : acceptable dans `Engine`, mono-thread sur ce chemin, mais pas dans `Broker`, qui calcule depuis des pools de threads. Sans `TZ` fixé, la glibc fait en plus un `stat("/etc/localtime")` à chaque conversion, ce qui multipliait le coût par 4 à 8.

## 4. Choix d'implémentation

Les trois options imposent d'écrire soi-même le moteur de récurrence ; la différence porte sur les primitives.

| Critère | Code d'origine (`struct tm`/`mktime`) | Boost.Date_Time | Abseil `absl/time` |
|---|---|---|---|
| Primitives calendaires | `struct tm`, calcul manuel | Riches : `nth_kday_of_month`, itérateurs | `CivilDay`, `GetWeekday`, `NextWeekday`/`PrevWeekday` |
| « 3ᵉ lundi du mois » | ~30 lignes | 1 appel | ~5 lignes |
| Heure d'été | Manuelle, fragile | Correcte via `local_time` | Correcte, instants sautés et répétés explicites |
| Fuseau | Global au processus (`setenv TZ`) | Par objet | Par objet (`absl::TimeZone`, tzdata IANA du système) |
| Sûr entre threads | Non | Oui | Oui (type valeur immuable) |
| Dépendance | Aucune | Nouvelle (composant compilé, port vcpkg) | Déjà utilisée partout |

**Retenu : Abseil.** Il est déjà une dépendance du projet, il traite correctement l'heure d'été et il donne un fuseau par appel, sans état global. Boost n'apporte que le vocabulaire `nth_kday`, qui se compose en quelques lignes avec Abseil.

## 5. La bibliothèque

**Emplacement.** `common/timeperiods/` produit la bibliothèque statique `timeperiods`, dans l'espace de noms `com::centreon::common::timeperiods` :

- `timeperiod` : la classe valeur et le moteur de récurrence ;
- `daterange`, `timerange` : les exceptions et les plages horaires ;
- `timezone` : `string_to_timezone()`, qui convertit une directive de fuseau (`:Europe/Paris`, `Europe/Paris`) en `absl::TimeZone` (`std::nullopt` pour un nom impossible à charger : l'appelant le signale et se rabat sur le fuseau local), et `local_timezone()`, le fuseau local du démon, résolu une fois.

La bibliothèque n'indexe pas les timeperiods : chaque consommateur les range avec sa propre clé.

Une `timeperiod` se construit depuis le message protobuf `Timeperiod` d'`engine_conf`. Le texte des directives (`monday`, `day 1 - 15 / 5`, …) est analysé par `common/engine_conf/timeperiod_helper` (`add_timeperiod_directive`).

**Fuseau par appel.** Chaque méthode d'évaluation (`check_time_against_period`, `check_time_against_period_for_notif`, `get_next_valid_time`, `get_next_invalid_time`, `duration_intersect`) prend un `absl::TimeZone`, par défaut `local_timezone()`. Le fuseau n'est pas une propriété de la timeperiod : il vient du contexte (hôte, service, contact). Les calculs de calendrier se font en jours civils Abseil (`CivilDay`), convertis en instants une seule fois par jour examiné. `timezone_manager` et `timezone_locker` sont supprimés, d'`Engine` comme de `Broker` : plus aucun `setenv`/`tzset`.

**Méthodes `const` et sûres entre threads.** Les méthodes d'évaluation ne modifient pas l'objet. Elles supposent que les exclusions ne forment pas de cycle (A exclut B qui exclut A) : le consommateur le vérifie une fois toutes ses timeperiods résolues, avec `timeperiod::check_cycle_or_clear_exclusions`, et les recherches ne tiennent donc aucune comptabilité de récursion. Un graphe d'exclusions en diamant est accepté.

**Exclusions.** Le constructeur ne lit pas les directives `exclude` : les exclusions sont liées à des pointeurs par `timeperiod::resolve(const Keys& exclusions, const Map& all, …)`, un patron qui cherche chaque clé dans la collection du consommateur. `exclusions` est n'importe quel conteneur parcourable dont les éléments sont des clés de `all` (vérifié à la compilation par un `static_assert`) : Engine passe tel quel le champ répété protobuf des noms, sans le copier. La clé est celle de ce consommateur : le nom pour Engine, l'identifiant pour BAM. Les exclusions trouvées remplacent les précédentes ; une clé introuvable est signalée (erreur comptée, exception `msg_fmt`) et simplement omise. `resolve` doit être rappelée après chaque changement de la collection, puisque les exclusions pointent dedans. Ensuite, `check_cycle_or_clear_exclusions`, appelée sur chaque timeperiod, renvoie `false` pour celle qui s'exclut elle-même, directement ou non, après avoir vidé ses exclusions, ce qui casse le cycle. La bibliothèque ne journalise rien : Engine journalise, compte une erreur et refuse la configuration (`applier::timeperiod::check_cycles_or_clear_exclusions`, lancée par `applier::state` après la résolution des timeperiods), BAM journalise et garde la timeperiod sans ses exclusions.

```mermaid
flowchart TD
    cfg["proto cfg::Timeperiod"] -->|"timeperiod(proto)"| tp["timeperiod<br/>pas encore d'exclusion"]
    tp -->|"resolve(clés, all)"| res["_exclusions : pointeurs dans all<br/>(non possédés)"]
    res -->|clé inconnue| miss["omise, comptée, msg_fmt"]
    res --> wait{{"toutes les timeperiods<br/>du consommateur résolues ?"}}
    wait -->|oui| cyc{"check_cycle_or_clear_exclusions()<br/>s'exclut elle-même, directement ou non ?"}
    cyc -->|"non : true"| ok["recherches : get_next_valid_time /<br/>get_next_invalid_time, la récursion se termine toujours"]
    cyc -->|"oui : false"| clr["_exclusions vidées : le cycle est cassé,<br/>les autres timeperiods du cycle passent"]
    clr --> eng["Engine : erreur comptée,<br/>configuration refusée"]
    clr --> bam["BAM : erreur journalisée,<br/>timeperiod gardée sans ses exclusions"]
```

**Logs.** Un `timeperiod` ne garde aucun logger et la bibliothèque n'utilise aucun logger global. La construction et `resolve` ne loggent rien : leur exception porte tout le message, et c'est l'appelant qui le logge. Les recherches (`check_time_against_period*`, `get_next_valid_time`, `get_next_invalid_time`, `duration_intersect`) prennent en dernier argument un `spdlog::logger*` facultatif, utilisé seulement pendant l'appel et transmis aux exclusions : avec lui elles tracent le nom et le résultat, sans lui elles ne tracent rien.

**Recherche.** `get_next_valid_time` examine au plus un an, jour par jour, en commençant par les exceptions dans l'ordre de priorité, puis les plages de la semaine, puis les exclusions. Quand la timeperiod n'a pas de plage hebdomadaire, la recherche saute directement au prochain début d'exception, ou au 1ᵉʳ du mois suivant quand une exception du mois est terminée. Une timeperiod sans plage ni exception (`none`) répond tout de suite. Si rien n'est trouvé, la fonction renvoie -1 pour une période de notification, et l'instant demandé sinon.

## 6. Les consommateurs

- **`Engine`** : la collection est `engine::timeperiods` (`timeperiod_map`, par nom, déclarés dans `globals.hh`). Seul l'*applier* de timeperiods y ajoute ou en retire des éléments. Les hôtes, services, contacts et escalades gardent des pointeurs vers ces objets et passent leur fuseau à chaque calcul. Les hôtes, services et contacts le chargent une fois, quand il est défini (`get_resolved_timezone()`), et gardent la chaîne configurée pour les macros et Broker.
- **BAM** : `reporting_stream` construit ses timeperiods à l'ouverture du stream, depuis les tables de reporting (`mod_bam_reporting_timeperiods`, `_exceptions`, `_exclusions`). Un dump de dimensions les vide ensuite et les reconstruit depuis les événements `dimension_timeperiod`, qui ne portent que les plages hebdomadaires : les événements d'exceptions et d'exclusions ne les mettent pas à jour. Le texte de la base est converti en protobuf par `add_timeperiod_directive`. Les timeperiods sont rangées par identifiant (`bam::timeperiod_map`), et leurs exclusions, lues comme des identifiants, y sont résolues. Le nom ne sert qu'à l'affichage ; l'identifiant le remplace quand la table n'en donne pas. Une directive illisible ou une timeperiod impossible à construire est journalisée et écartée sans arrêter le module. `20-bam.so` est lié à `timeperiods`.
- **L'agent** garde `common/timeperiod_utils` (voir §10).

La séquence ci-dessous montre comment chaque consommateur crée ses timeperiods : les mêmes appels à la bibliothèque, depuis des sources différentes, sous des clés différentes, avec une réaction différente aux erreurs.

```mermaid
sequenceDiagram
    participant CFG as fichiers .cfg
    participant AS as Engine<br/>applier::state
    participant AT as Engine<br/>applier::timeperiod
    participant TP as common::timeperiods<br/>timeperiod
    participant RS as BAM<br/>reporting_stream
    participant DB as MariaDB<br/>mod_bam_reporting_*

    rect rgb(225, 238, 255)
    Note over CFG,TP: Engine, au démarrage et à chaque reload, clé : nom
    AS->>CFG: parser::parse
    CFG-->>AS: State avec les protos Timeperiod (add_timeperiod_directive)
    loop chaque timeperiod ajoutée par le diff
        AS->>AT: add_object(proto)
        AT->>TP: timeperiod(proto)
        AT->>AT: engine::timeperiods[nom] = tp
    end
    Note over AS,AT: modify_object : set_days / set_exceptions sur place<br/>remove_object : retirée d'engine::timeperiods
    loop chaque timeperiod du State
        AS->>AT: resolve_object(proto)
        AT->>TP: resolve(noms exclus, engine::timeperiods)
        TP-->>AT: msg_fmt si un nom est inconnu
    end
    AS->>AT: check_cycles_or_clear_exclusions(err)
    loop chaque timeperiod
        AT->>TP: check_cycle_or_clear_exclusions()
    end
    AT-->>AS: msg_fmt si cycle, configuration refusée (-v : affiché)
    end

    rect rgb(255, 236, 220)
    Note over TP,DB: BAM, à l'ouverture du stream, clé : identifiant
    RS->>DB: SELECT timeperiods, exceptions, exclusions
    DB-->>RS: lignes
    RS->>RS: protos par identifiant (add_timeperiod_directive, cellule illisible journalisée)
    loop chaque proto
        RS->>TP: timeperiod(proto)
        RS->>RS: _timeperiods[id] = tp (échec journalisé, écartée)
    end
    loop chaque timeperiod avec exclusions
        RS->>TP: resolve(identifiants exclus, _timeperiods)
    end
    loop chaque timeperiod avec exclusions
        RS->>TP: check_cycle_or_clear_exclusions()
    end
    Note over TP,RS: toute erreur est journalisée, la timeperiod est gardée
    Note over RS,DB: dump de dimensions : _timeperiods vidée, puis reconstruite<br/>depuis dimension_timeperiod (plages hebdomadaires seulement)
    end
```

| | Engine | BAM |
|---|---|---|
| Source | fichiers `.cfg` | tables `mod_bam_reporting_*`, puis dumps de dimensions |
| Clé | nom | identifiant |
| Moment | démarrage et chaque reload | ouverture du stream, et chaque dump de dimensions |
| Exclusion inconnue, cycle | erreur comptée, configuration refusée | journalisé, timeperiod gardée |
| Mise à jour | sur place (`modify_object`) | tout vidé, puis reconstruit |

## 7. Différences de comportement avec l'ancien code

Ces différences sont voulues ; elles corrigent des défauts de l'ancien code. Un comparateur entre l'ancien algorithme (`timeperiod_utils`) et la bibliothèque, sur 474 000 cas et 33 formes d'exceptions, ne montre pas d'autre écart.

- **Heure d'été** : une plage raccourcie par le passage à l'heure d'été est calculée sur l'heure qui existe ; à l'heure d'hiver, une heure répétée est prise à sa première occurrence ; l'intervalle d'une exception (`/ N`) compte des jours civils et non des tranches de 24 heures.
- **Jours comptés depuis la fin du mois** : `day -1` n'est valide que le dernier jour du mois (l'ancien code le tenait pour valide tout le mois) ; `day -1 - 2` va du dernier jour au 2 du mois suivant (l'ancien code ne le trouvait jamais valide).
- **Date absente une année** : `february 29 - march 5` n'est pas valide les années sans 29 février (l'ancien code la tenait pour valide dès le 1ᵉʳ janvier).
- **Priorité des exceptions dans `get_next_invalid_time`** : une exception qui couvre le jour remplace les plages de la semaine, comme dans `get_next_valid_time`. L'ancien code lisait les plages de la semaine : une timeperiod qui en excluait une autre pouvait rester invalide jusqu'à minuit.
- **Exclusions cycliques** : une timeperiod qui s'exclut elle-même, directement ou par d'autres, est refusée. L'ancien code d'`Engine` descendait en récursion jusqu'au débordement de pile.
- **Analyse des plages horaires** : les heures au-delà de 24, les minutes au-delà de 59 et `24:mm` avec `mm > 0` sont refusées ; l'ancien analyseur les acceptait.
- **BAM** : les exceptions et les exclusions des timeperiods sont maintenant prises en compte dans le calcul de disponibilité.

## 8. Performances

Les micro-benchmarks google-benchmark de `common/benchmark/timeperiods_bench.cc` mesurent chaque consommateur sur les mêmes formes de timeperiod : `BM_engine_*` (`Engine`), `BM_bam_*` (BAM, depuis le texte de la base), `BM_agent_*` (l'agent, avec l'ancien algorithme). Ils sont compilés avec les tests (`WITH_TESTING`) :

```bash
ninja -C build timeperiods_bench
taskset -c 2 build/common/benchmark/timeperiods_bench --benchmark_repetitions=10 --benchmark_enable_random_interleaving=true
```

Le programme fixe `TZ=:Europe/Paris`. Les instants de référence sont fixes et dans le futur, car `Engine` ramène un instant passé à l'heure courante. Le tableau donne le minimum de 10 répétitions, sur un seul cœur ; le bruit est inférieur à 4 %.

| Scénario | Avant optimisations | Final |
|---|---|---|
| `BM_engine_check_24x7` | 230 ns | 82 ns |
| `BM_engine_check_workhours_outside` | 510 ns | 250 ns |
| `BM_engine_gnvt_workhours_search` (samedi → lundi) | 499 ns | 252 ns |
| `BM_engine_gnvt_exceptions` (3ᵉ lundi du mois) | 521 ns | 305 ns |
| `BM_engine_gnvt_exclusion` | 586 ns | 281 ns |
| `BM_engine_gnvt_exclusion_chain/16` | 594 µs | 331 µs |
| `BM_engine_gnvt_none` (timeperiod `none`) | 31 µs | 7 ns |
| `BM_engine_gnvt_long_exception_excl` (exclusion d'une exception de 5 ans) | 298 µs | 1,4 µs |
| `BM_bam_duration_intersect_month_24x7` | 10,3 µs | 5,3 µs |
| `BM_bam_duration_intersect_month_exclusion` | 26,2 µs | 14,8 µs |

« Avant optimisations » est la bibliothèque une fois l'extraction faite, avant les derniers changements de performance :

- la recherche s'arrête dès qu'un instant valide est trouvé ;
- le fuseau local est résolu une seule fois ;
- une seule conversion de jour civil par jour examiné ;
- l'occurrence d'une exception est calculée directement au lieu de parcourir l'exception depuis son début ;
- une timeperiod sans plage ni exception n'est pas parcourue ;
- les cycles d'exclusions sont vérifiés une fois, à la résolution des timeperiods, et les recherches ne tiennent plus l'ensemble des timeperiods en cours d'évaluation : 5 à 7 % de moins sur les chaînes d'exclusions (mesure A/B appariée), rien de mesurable avec une seule exclusion.

Pour comparaison, l'agent, qui garde l'ancien algorithme, mesure 418 ns sur `BM_agent_in_period_inside` et 905 ns sur `BM_agent_next_valid_outside`, recherche par nom comprise, contre 81 ns et 252 ns pour les scénarios équivalents d'`Engine`.

**Fuseau d'un hôte, d'un service ou d'un contact.** `Engine` le chargeait depuis sa directive avant chaque calcul. Il le charge désormais une fois, quand la directive est définie (`get_resolved_timezone()`). `BM_engine_timezone_resolve_named` (`:Europe/Paris`, 13 ns) et `BM_engine_timezone_resolve_empty` (sans directive, 7 ns) mesurent ce chargement, c'est-à-dire le coût économisé par calcul : 8 à 16 % d'une vérification simple comme `BM_engine_check_24x7`.

## 9. Tests

Les tests unitaires sont dans `common/tests/timeperiods/` (`ut_common`) :

- `get_next_valid_time/*` : les tests historiques d'`Engine`, déplacés (jours de semaine, dates, intervalles, priorité, exclusions, heure d'été, fuseaux) ;
- `get_next_invalid_time.cc`, `calculate_time_from_*.cc` : caractérisation des fonctions internes ;
- `bam_legacy_timeperiods.cc` : rejoue les configurations de test de l'ancien code BAM, en passant par l'analyse du texte ; la bibliothèque trouve la bonne réponse sur toutes, exceptions et exclusions comprises ;
- `exception_only_period.cc`, `empty_timerange.cc`, `unresolved_exclusion.cc`, `exclusion_cycle.cc`, `timeperiod_directive.cc` : un test par défaut corrigé (§7) ;
- `timezone_database.cc` : vérifie que la base des fuseaux est disponible.

Les tests d'`Engine` (`ut_engine`, filtres `*imeperiod*` et `*configuration*`) et de BAM (`ut_broker`) couvrent l'usage par chaque consommateur. Côté Robot, les suites `bam/bam_pb.robot`, `broker-engine/notifications.robot` et `notifications2.robot` passent par les timeperiods.

## 10. Limites connues

- **L'agent** utilise encore `common/timeperiod_utils`, donc l'ancien algorithme et ses défauts (§7). Le faire passer à la bibliothèque est un travail à part.
- **Fuseaux** : `absl::LoadTimeZone` ne connaît que les noms IANA. Une chaîne POSIX (`CET-1CEST`), que l'ancien code acceptait via `setenv`, donne le fuseau local du démon ; `Engine` le signale par un avertissement de configuration pour l'hôte, le service ou le contact concerné. Le fuseau local est résolu au premier usage : un changement de `/etc/localtime` n'est vu qu'au redémarrage.
- **Exceptions BAM** : depuis la version 23.04, plus rien n'alimente les tables `mod_bam_reporting_timeperiods_exceptions` et `_exclusions`. Le calcul BAM sait traiter les exceptions, mais il n'en reçoit pas.
- **Chaînes d'exclusions** : le coût croît vite avec la profondeur (2,3 µs à la profondeur 2, 37 µs à 8, 331 µs à 16), car chaque niveau refait sa propre recherche jour par jour.
