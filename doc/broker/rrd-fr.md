# Stream RRD de Broker — écriture des graphes et rétention des points en retard

<!-- TOC -->
* [Stream RRD de Broker — écriture des graphes et rétention des points en retard](#stream-rrd-de-broker--écriture-des-graphes-et-rétention-des-points-en-retard)
  * [1. Place du module dans Broker](#1-place-du-module-dans-broker)
    * [Événements reçus](#événements-reçus)
  * [2. Composants](#2-composants)
    * [Configuration de l'output](#configuration-de-loutput)
  * [3. Fichiers RRD](#3-fichiers-rrd)
    * [3.1 Disposition](#31-disposition)
    * [3.2 Création et cache de modèles](#32-création-et-cache-de-modèles)
    * [3.3 Valeurs écrites](#33-valeurs-écrites)
    * [3.4 librrd et rrdcached](#34-librrd-et-rrdcached)
  * [4. Écriture d'un point](#4-écriture-dun-point)
    * [4.1 Contrat avec le failover](#41-contrat-avec-le-failover)
    * [4.2 Séquence](#42-séquence)
    * [4.3 Aiguillage](#43-aiguillage)
  * [5. Rebuild et suppression de graphes](#5-rebuild-et-suppression-de-graphes)
    * [5.1 Rebuild](#51-rebuild)
    * [5.2 Écriture d'un lot de rebuild](#52-écriture-dun-lot-de-rebuild)
    * [5.3 Suppression](#53-suppression)
  * [6. Rétention : le problème et les principes](#6-rétention--le-problème-et-les-principes)
    * [6.1 Pourquoi des points arrivent en retard](#61-pourquoi-des-points-arrivent-en-retard)
    * [6.2 Principes](#62-principes)
    * [6.3 Cycle de vie d'un buffer](#63-cycle-de-vie-dun-buffer)
  * [7. Buffers](#7-buffers)
    * [7.1 Mémoire et budget](#71-mémoire-et-budget)
    * [7.2 Fichiers de buffer](#72-fichiers-de-buffer)
    * [7.3 Démarrage](#73-démarrage)
    * [7.4 Buffer perdu : récupération par rebuild](#74-buffer-perdu--récupération-par-rebuild)
  * [8. Fusions](#8-fusions)
    * [8.1 Choix du buffer à fusionner](#81-choix-du-buffer-à-fusionner)
    * [8.2 Exclusion avec les écritures](#82-exclusion-avec-les-écritures)
    * [8.3 Arrêt et durée de vie](#83-arrêt-et-durée-de-vie)
  * [9. La fusion d'un lot](#9-la-fusion-dun-lot)
    * [9.1 Algorithme](#91-algorithme)
    * [9.2 Construction du temporaire](#92-construction-du-temporaire)
    * [9.3 COUNTER et DERIVE : l'amorce](#93-counter-et-derive--lamorce)
    * [9.4 Après la fusion](#94-après-la-fusion)
    * [9.5 Échecs](#95-échecs)
  * [10. Concurrence](#10-concurrence)
  * [11. Exploitation](#11-exploitation)
    * [11.1 Journaux](#111-journaux)
    * [11.2 Statistiques](#112-statistiques)
  * [12. Limites acceptées](#12-limites-acceptées)
  * [13. Tests](#13-tests)
<!-- TOC -->

Ce document décrit le module RRD de `Broker` (`broker/rrd/`, bibliothèque `70-rrd.so`) : d'où viennent ses événements, comment il écrit les fichiers RRD des graphes de métriques et de statuts, et comment il garde les points que RRD refuse parce qu'ils sont plus anciens que la dernière mise à jour de leur fichier, pour les fusionner plus tard dans ce fichier. Les schémas suivent le code ; les fichiers cités sont dans `broker/rrd/src/` sauf mention contraire.

## 1. Place du module dans Broker

Le stream RRD ne lit pas la base : il reçoit des événements déjà calculés par `unified_sql`. Sur une plateforme standard, deux processus `cbd` tournent sur le central :

- `central-broker` reçoit les événements des pollers, les écrit en base avec `unified_sql` et publie pour chaque contrôle un point de chaque métrique (`pb_metric`) et un point du statut du service (`pb_status`) ;
- `central-rrd` les reçoit par un output BBDO (`centreon-broker-rrd`, TCP, port 5670 dans `broker/config/central-broker.json.in`) et les écrit dans les fichiers RRD avec son output de type `rrd`.

```mermaid
flowchart LR
    subgraph poller["Poller"]
        E["centengine + cbmod"]
    end
    subgraph central["cbd central-broker"]
        U["unified_sql<br/>stream_storage.cc, rebuilder.cc"]
        MX1["muxer de l'output<br/>centreon-broker-rrd"]
    end
    subgraph rrdcbd["cbd central-rrd"]
        IN["input BBDO :5670"]
        MX2["muxer de l'output rrd"]
        F["failover<br/>(thread de l'output)"]
        S["rrd::stream&lt;T&gt;"]
        RM["retention_manager"]
    end
    E -->|BBDO| U
    U -->|"pb_metric, pb_status,<br/>RebuildMessage,<br/>RemoveGraphsMessage"| MX1
    MX1 -->|BBDO TCP| IN
    IN --> MX2 --> F --> S
    S -->|"librrd ou rrdcached"| RRD[("metrics/&lt;metric_id&gt;.rrd<br/>status/&lt;index_id&gt;.rrd")]
    S --> RM
    RM --> PROT[("&lt;id&gt;.prot")]
    RM -->|"fusion, pool asio"| RRD
```

### Événements reçus

Le filtre de l'endpoint (`connector.cc`, `_rrd_stream_filter`) n'accepte que ces événements :

| Événement | Producteur | Traitement |
|---|---|---|
| `storage::pb_metric` (BBDO 3) | `unified_sql`, `stream_storage.cc` : un par métrique de perfdata et par contrôle, sauf si l'index est verrouillé | Point de la métrique `metric_id` : `time`, `value`, `value_type`, `interval` (intervalle de contrôle × `interval_length`), `rrd_len` |
| `storage::pb_status` (BBDO 3) | `unified_sql`, `stream_storage.cc` : un par contrôle effectué | Point du statut de l'index `index_id` : `time`, `state` (dernier état HARD), `interval`, `rrd_len` |
| `storage::metric`, `storage::status` (BBDO 2) | `unified_sql` d'un `cbd` en BBDO 2 | Convertis en protobuf par leur `convert_to_pb()` (`bbdo/storage/`), puis traités comme en BBDO 3 : un seul chemin de code |
| `storage::pb_rebuild_message` | `unified_sql`, `rebuilder.cc` | Reconstruction des graphes depuis `data_bin` (§ 5) |
| `storage::pb_remove_graph_message`, `storage::remove_graph` | `unified_sql`, `stream.cc` (suppression de métriques ou d'index) | Suppression des fichiers et de leur rétention (§ 5.3) |

Un événement d'un autre type donne un WARNING « RRD: unknown BBDO message received ». `write_metrics` et `write_status` à `false` font ignorer respectivement les métriques et les statuts.

## 2. Composants

| Fichier | Rôle |
|---|---|
| `main.cc` | Point d'entrée du module : enregistre les événements `storage` et la couche `RRD` (niveaux 1 à 7) ; parent `10-neb.so` |
| `factory.cc` | Lit la configuration de l'endpoint `rrd` et construit le `connector` |
| `connector.cc` | Endpoint : déclare le filtre, résout les chemins (`realpath`, `/` final) et ouvre le `stream` qui convient au backend |
| `stream.cc` | `stream<T>` : aiguille chaque événement, écrit les points, gère rebuild et suppression ; possède le backend et le `retention_manager` |
| `lib.cc`, `lib.hh` | Backend librrd : `rrd_update_r`, `rrd_updatex_r`, `rrd_lastupdate_r`, `rrd_info_r` |
| `cached.hh` | Backend rrdcached (socket Unix ou TCP sur `localhost`) : `UPDATE`, `FLUSH`, `FORGET` ; la création de fichiers passe par librrd |
| `backend.hh` | Interface commune, `update_result`, `last_update_in_refusal()` |
| `creator.cc` | Création des fichiers RRD : cache de modèles, `rrd_create_r2()`, sources de fusion |
| `retention_manager.cc` | Buffers des points refusés, budget mémoire, fichiers `.prot`, choix et exécution des fusions |
| `merge.cc` | Fusion d'un lot dans un fichier RRD par `rrd_create --source` |
| `proto/rrd_retention.proto` | Format des fichiers de buffer (`MetricRetentionBatch`, `StatusRetentionBatch`) |

```mermaid
classDiagram
    class connector {
        open() stream
    }
    class stream~T~ {
        write(d) int
        flush() int
        stop() int
        statistics(tree)
        -_write_point(k, params, p)
        -_rebuild_data(rm)
        -_remove(k)
        -_end_rebuild(k, last)
    }
    class backend {
        <<interface>>
        open(path)
        open(path, len, from, step, type)
        update(t, value) update_result
        update(deque)
        remove(path)
        flush(path)
    }
    class lib
    class cached~T~
    class creator {
        create(...)
        create_exact(..., sources)
    }
    class retention_manager {
        route(k, t) route_decision
        set_last_update(k, t)
        add(k, params, p, last_update, rebuilding)
        remove(k)
        take_rebuilt(k)
        evaluate()
        stop()
    }
    class merge_into_rrd {
        <<function>>
    }
    connector ..> stream : crée
    stream *-- backend : _backend
    stream *-- retention_manager : _retention
    backend <|-- lib
    backend <|-- cached
    cached *-- lib : création des fichiers
    lib *-- creator
    retention_manager ..> merge_into_rrd : sur le pool
    merge_into_rrd ..> creator
    merge_into_rrd ..> lib
```

`stream<T>` est instancié pour trois backends : `lib` (librrd en direct), `cached<local::stream_protocol::socket>` (clé `path`) et `cached<ip::tcp::socket>` (clé `port`). `connector::open()` choisit dans cet ordre : `path`, puis `port`, sinon librrd.

### Configuration de l'output

| Clé | Rôle | Défaut |
|---|---|---|
| `metrics_path` | Répertoire des fichiers RRD des métriques et de leurs buffers ; obligatoire si `write_metrics` | — |
| `status_path` | Répertoire des fichiers RRD des statuts et de leurs buffers ; obligatoire si `write_status` | — |
| `write_metrics`, `write_status` | Écrire les métriques, les statuts | `true` |
| `path` | Socket Unix de rrdcached | librrd |
| `port` | Port TCP de rrdcached sur `localhost` | librrd |
| `cache_size` | Nombre de modèles de fichiers RRD gardés par le `creator` | 16 |
| `retention_buffer_orphan_interval` | Un buffer qui n'a rien reçu depuis cette durée est fusionné (s) | 3600 |
| `retention_merge_samples_threshold` | Un buffer qui atteint ce nombre de points est fusionné | 2048 |
| `retention_buffer_memory_limit` | Mémoire des points de l'ensemble des buffers de l'output, en octets, au moins 1 Mio ; au-delà, les plus gros vont sur disque | 268435456 (256 Mio) |

Les trois clés de rétention refusent 0 et une valeur non numérique (`msg_fmt` qui nomme l'endpoint). Une clé inconnue est ignorée ; `ignore_update_errors`, qui n'avait aucun effet, est ignorée avec un WARN qui nomme l'endpoint.

## 3. Fichiers RRD

### 3.1 Disposition

Chaque métrique a son fichier `<metrics_path>/<metric_id>.rrd`, chaque service a son fichier de statut `<status_path>/<index_id>.rrd`. `creator::_open()` les crée avec `rrd_create_r2()` :

| Élément | Valeur |
|---|---|
| Pas de base | 1 s |
| Source de données | `DS:value:<TYPE>:<10 × intervalle>:U:U` : un seul DS nommé `value`, de type GAUGE, COUNTER, DERIVE ou ABSOLUTE (GAUGE pour un statut), heartbeat de 10 intervalles |
| Archive fine | `RRA:AVERAGE:0.5:<intervalle>:<rrd_len / intervalle + 1>` |
| Archive horaire | `RRA:AVERAGE:0.5:3600:<rrd_len / 3600 + 1>`, seulement si l'intervalle est inférieur à 3600 s |
| Droits | `rrd_create` crée en `rw-r-----` ; le groupe reçoit l'écriture, nécessaire à rrdcached |

L'intervalle vient de l'événement (60 s s'il vaut 0) ; `creator` prend 300 s et 31 jours si l'intervalle ou `rrd_len` lui arrivent à 0. `lib::info()` relit cette disposition (intervalle = `pdp_per_row` de la première archive × pas de base, rétention, type) : la fusion s'en sert pour recréer le fichier à l'identique.

### 3.2 Création et cache de modèles

Le premier point d'un identifiant crée son fichier avec un départ à `t − 1`, pour que ce point soit accepté. Pour ne pas appeler `rrd_create` à chaque nouvelle métrique, `creator::create()` garde jusqu'à `cache_size` modèles vides, un par combinaison (rétention, intervalle, type), dans le répertoire des métriques (`tmpl_<from>_<len>_<step>_<type>.rrd`), et copie un modèle (`sendfile`) quand son départ est antérieur à celui demandé. Le cache est vidé au reload (`stream::update()` → `backend::clean()`). Le rebuild et la fusion créent sans modèle.

### 3.3 Valeurs écrites

`rrd_value()` (`merge.cc`) formate une valeur comme RRD la lit, pour l'écriture directe comme pour la fusion :

| Type | Valeur écrite |
|---|---|
| GAUGE | flottant (`{:f}`) |
| COUNTER, ABSOLUTE | entier non signé |
| DERIVE | entier signé |
| Statut | `100` (OK), `75` (WARNING), `0` (CRITICAL), `U` (UNKNOWN ou autre) |

Un point de statut garde l'état `Engine` (borné à 3), pas la valeur écrite : chaque état tient ainsi sur un octet dans les fichiers de buffer.

Le rebuild (`_rebuild_data`) écrit les statuts de la même façon, `U` compris : la période UNKNOWN reste un trou du graphe, comme en écriture directe, au lieu de recevoir l'état précédent étalé par le heartbeat.

### 3.4 librrd et rrdcached

| | librrd (`lib`) | rrdcached (`cached<T>`) |
|---|---|---|
| Écriture d'un point | `rrd_update_r()` | `UPDATE <fichier> <t>:<v>` ; rrdcached garde le point en mémoire et l'écrit plus tard |
| Refus d'un point trop ancien | Message « illegal attempt to update using time X when last update time is Y » | Même message, avec `Y.000000` |
| Autre erreur | ERROR « RRD: failed to update value in file », point perdu | Idem ; une erreur de connexion lève une exception, que le failover traite (reconnexion) |
| Création | `creator` | `creator` (rrdcached ne crée pas de fichier) |
| Écriture d'un rebuild | `rrd_updatex_r(RRD_SKIP_PAST_UPDATES)` | `FLUSH`, puis librrd comme à gauche |
| Suppression | `remove()` | `FORGET`, puis `remove()` |
| `flush(path)` avant une fusion | rien | `FLUSH`, qui lève une exception en cas d'échec |

Le refus n'est pas une erreur du backend : `update()` rend un `update_result` : son `outcome` (`written`, `refused` ou `failed`) et, avec un refus, la `last_update` qu'il contient, et c'est le stream qui décide (§ 4). `last_update_in_refusal()` lit Y dans le message, partie décimale ignorée ; 0 si le message n'a pas cette forme. Avec rrdcached, la fusion appelle `flush()` depuis un thread du pool pendant que le stream écrit depuis le thread du failover : la socket est protégée par `_socket_m`.

**Versions.** Le module demande librrd 1.5.0 au minimum : `rrd_updatex_r()` avec `RRD_SKIP_PAST_UPDATES` (`update --skip-past-updates`) et `rrd_create_r2()` avec des sources (`create --source`) datent de cette version, et la compilation échoue avec une version plus ancienne. Les distributions empaquetées livrent toutes une version plus récente : 1.7.0 (EL8), 1.7.2 (EL9, Debian 12 et 13, Ubuntu 22.04 et 24.04), 1.8.0 (EL10). Deux comportements n'ont été vérifiés que sur 1.7.2 : les règles de construction du temporaire (§ 9.2) et la forme du message de refus lue par `last_update_in_refusal()`. Si ce message change, chaque refus donne le WARNING de format inconnu et le point va au buffer avec L inconnu (§ 4.3) : rien n'est perdu, mais chaque point suivant est de nouveau tenté.

## 4. Écriture d'un point

### 4.1 Contrat avec le failover

Le stream est conduit par le thread de son `failover` (`broker/core/src/processing/failover.cc`) :

| Appel | Quand | Ce que fait le stream | Rendu |
|---|---|---|---|
| `write(d)` | Pour chaque événement lu dans le muxer | Traite l'événement, puis `_retention->evaluate()` | 1 : l'événement est acquitté tout de suite |
| `flush()` | Quand le muxer et le stream n'ont rien à lire : aussitôt après des écritures, sinon au plus une fois par seconde | `_retention->evaluate()` | 0 |
| `stop()` | À l'arrêt et au reload qui recrée le stream | `_retention->stop()` (§ 8.3) | 0 |
| `update()` | Au reload qui garde le stream | Vide le cache de modèles | — |
| `read()` | — | Lève `exceptions::shutdown` : le stream ne produit rien | — |
| `statistics()` | Statistiques de l'endpoint | Celles de la rétention (§ 11.2) | — |

Acquitter un point mis en buffer ne perd rien à un arrêt propre : `stop()` écrit les buffers sur disque. En revanche, une écriture vers un fichier en cours de fusion attend la fin de la fusion avant de rendre la main : l'événement n'est acquitté qu'une fois écrit, et les suivants restent dans le muxer (§ 8.2).

### 4.2 Séquence

```mermaid
sequenceDiagram
    participant F as failover
    participant S as stream
    participant R as retention_manager
    participant B as backend
    F->>S: write(pb_metric)
    S->>R: event_received()
    alt métrique en cours de rebuild
        S->>R: add(k, params, p, 0, rebuilding = true)
    else
        S->>S: _write_point(k, params, p)
        S->>R: route(k, t)
        Note over S,R: k a un buffer : merge_guard(k) attend la fin d'une fusion de ce fichier, puis route(k, t) de nouveau
        alt duplicate (t == L connu)
            S-->>S: ERROR « ignored update error »
        else buffer (t < L connu)
            S->>R: add(k, params, p, 0)
        else write, write_with_buffer
            S->>B: open(path), sinon création (départ t − 1)
            S->>B: update(t, valeur)
            alt écrit
                S->>R: set_last_update(k, t), si k a un buffer
            else refusé, Y == t
                S-->>S: ERROR « ignored update error »
            else refusé, Y < t ou inconnu
                S-->>S: WARNING « late point … buffered for merge »
                S->>R: add(k, params, p, Y)
            else autre erreur
                S-->>S: ERROR « failed to update value », point perdu
            end
        end
    end
    S->>R: evaluate()
    S-->>F: 1
```

### 4.3 Aiguillage

Un point est toujours tenté en direct, sauf si la rétention connaît déjà la dernière mise à jour L de son fichier, apprise par un refus et gardée dans le buffer de l'identifiant (`retention_manager::route()`) :

```mermaid
flowchart TD
    P["point (k, t)"] --> Q{"buffer de k<br/>avec L connu ?"}
    Q -->|non| W["écriture directe"]
    Q -->|"oui, t > L"| W
    Q -->|"oui, t == L"| DUP["ERROR doublon<br/>point écarté"]
    Q -->|"oui, t < L"| BUF["buffer<br/>sans tentative (DEBUG)"]
    W --> RES{"résultat"}
    RES -->|écrit| OK["set_last_update(k, t) :<br/>L avance si un buffer existe"]
    RES -->|"refusé, Y == t"| DUP
    RES -->|"refusé, Y < t"| LATE["WARNING point en retard<br/>buffer, L = Y"]
    RES -->|"refusé, Y illisible"| LATE2["WARNING format inconnu<br/>buffer, L inconnu"]
    RES -->|autre erreur| ERR["ERROR, point perdu"]
```

Conséquences :

- **Les données dans l'ordre ne coûtent rien de plus.** Des données ordonnées sont écrites directement, sans buffer ni fusion : le seul surcoût est la recherche de l'identifiant dans la table des buffers.
- **Un refus par épisode.** Après le premier refus, L est connu : les points suivants plus anciens vont au buffer sans tentative d'écriture, avec un log DEBUG. Le WARNING n'est donc émis qu'une fois par épisode de désordre et par identifiant. Un point écrit avec succès fait avancer L.
- **Le doublon exact reste une ERROR.** Un point à L est le dernier point déjà écrit : `Engine` ne devrait jamais l'envoyer deux fois. Il révèle un doublon envoyé par `Engine` ; le teardown des tests Robot (`tests/resources/resources.resource`) échoue s'il le trouve. Seul le doublon de L est détecté : un doublon d'un point plus ancien va au buffer comme un point en retard, et la fusion le traite sans dommage.
- **Si Y ne peut pas être lu**, le point va au buffer avec L inconnu : le point suivant est de nouveau tenté, et redonne un WARNING s'il est refusé.

## 5. Rebuild et suppression de graphes

### 5.1 Rebuild

Un rebuild, demandé depuis l'interface de Centreon, reconstruit les fichiers de métriques et de statuts à partir de `data_bin`. `unified_sql` (`rebuilder.cc`) envoie trois sortes de `RebuildMessage` :

```mermaid
sequenceDiagram
    participant U as unified_sql (rebuilder)
    participant S as stream RRD
    participant R as retention_manager
    participant B as backend
    U->>S: START {metric_id → index_id}
    loop pour chaque métrique, puis son statut
        S->>S: _remove(k) : attend une fusion du fichier
        S->>R: remove(k) : buffer et .prot supprimés
        S->>B: remove(fichier)
    end
    Note over S: identifiants marqués « en rebuild »
    U-)S: pb_metric courant d'une métrique en rebuild
    S->>R: add(k, …, rebuilding = true) : mis de côté, jamais fusionné
    U->>S: DATA {metric_id → points de data_bin}
    S->>B: création sans modèle (départ = 1er point − intervalle)
    S->>B: update(lot) avec RRD_SKIP_PAST_UPDATES
    Note over S: last_rebuilt = date du dernier point reconstruit
    U->>S: END {metric_id → index_id}
    S->>R: take_rebuilt(k) : points mis de côté (mémoire et disque)
    loop pour chaque point mis de côté
        alt t == last_rebuilt
            S-->>S: DEBUG, déjà écrit par le rebuild
        else
            S->>S: _write_point(k, params, p) : aiguillage normal
        end
    end
```

- Les statuts sont reconstruits à partir du champ `status` des points des métriques : 100, 75, 0, ou `U` pour un état supérieur à 2 (§ 3.3) ; un index partagé par plusieurs métriques n'est reconstruit qu'une fois.
- Les points courants reçus entre START et END vont dans le buffer de leur identifiant, marqué `rebuilding` : il profite du budget mémoire et de l'écriture sur disque à l'arrêt, et il est exclu du choix des fusions jusqu'à END. Les attendre en bloquant le stream n'est pas possible : END arrive par le muxer, derrière eux.
- À END, un point plus récent que le rebuild est écrit directement ; un point à `last_rebuilt` est écarté sans l'ERROR de doublon ; un point plus ancien est refusé par RRD et part en rétention : il peut manquer dans `data_bin` (point d'arriéré arrivé après la lecture de la base), et la fusion le garde.
- Un rebuild interrompu par l'arrêt de `cbd` ne reprend pas au redémarrage : les points mis de côté sont sur disque et seront fusionnés comme des points en retard.

### 5.2 Écriture d'un lot de rebuild

`backend::update(deque)` écrit un lot trié en un appel avec `RRD_SKIP_PAST_UPDATES` : un point qui n'est pas plus récent que la dernière mise à jour est sauté au lieu de faire perdre tous les points suivants. Avec rrdcached, le fichier est d'abord vidé par `FLUSH`, puis écrit par librrd, car un `UPDATE` rrdcached s'arrête à la première valeur refusée.

### 5.3 Suppression

`RemoveGraphsMessage` (liste de métriques et d'index) et l'ancien `remove_graph` suppriment le fichier et la rétention de chaque identifiant (`stream::_remove()`) : prise du `merge_guard` (attente de la fin d'une fusion de ce fichier), suppression du buffer et de son `.prot`, puis du fichier RRD (`FORGET` d'abord avec rrdcached). Les deux retirent aussi l'identifiant des rebuilds en cours.

## 6. Rétention : le problème et les principes

### 6.1 Pourquoi des points arrivent en retard

RRD n'accepte un point que s'il est strictement postérieur à la dernière mise à jour (L) de son fichier. Les points d'un identifiant n'arrivent pas toujours dans l'ordre : arriéré d'un poller après une coupure, rechargement depuis le disque des files d'un muxer, fichier RRD écrit par un autre outil, plus tard pollers en haute disponibilité. RRD refuse un tel point : la rétention le garde jusqu'à pouvoir le fusionner dans son fichier.

### 6.2 Principes

1. **Aucun point perdu**, quel que soit le type (GAUGE, COUNTER, DERIVE, ABSOLUTE, statut) : un point refusé parce qu'il est en retard est gardé, puis fusionné dans son fichier.
2. **Les données dans l'ordre ne coûtent rien de plus** : des données ordonnées s'écrivent directement (§ 4.3).
3. **L'ERROR de doublon reste un détecteur** réservé au doublon exact ; un point en retard donne un WARNING, une fois par épisode.
4. **On ne conçoit pas pour le plantage** : un plantage perd déjà ce que gardent en mémoire les files du muxer et rrdcached. En revanche, **un arrêt propre ou un reload ne perd rien**, sauf si l'écriture des buffers échoue (disque plein, droits) : leurs points sont alors absents des graphes, mais restent dans la table `data_bin`, et un rebuild des graphes concernés les récupère (voir § 7.4).
5. **Le format des buffers peut évoluer** d'une version de `Broker` à l'autre sans être mal relu : protobuf, champs jamais réutilisés.

### 6.3 Cycle de vie d'un buffer

Un buffer existe par identifiant (`key` = identifiant et booléen « statut ») qui a eu au moins un point en retard ou mis de côté par un rebuild.

```mermaid
stateDiagram-v2
    [*] --> Memoire: add() après un refus
    [*] --> Disque: démarrage, fichier .prot trouvé
    Memoire --> Memoire: add() d'un point
    Memoire --> Disque: budget mémoire dépassé ou stop()
    Disque --> Mixte: add() d'un point
    Mixte --> Disque: budget mémoire dépassé ou stop()
    Memoire --> EnFusion: choisi (orphelin, taille, épisode complet, fin d'épisode)
    Disque --> EnFusion: choisi
    Mixte --> EnFusion: choisi
    EnFusion --> [*]: succès, plus aucun point
    EnFusion --> Amorce: succès, COUNTER ou DERIVE
    EnFusion --> Disque: échec, points écrits sur disque, délai de réessai
    Amorce --> Memoire: add() d'un point
    Amorce --> [*]: orphelin sans point (_scan)
    Memoire --> [*]: remove() ou START d'un rebuild
    Disque --> [*]: remove() ou START d'un rebuild
    [*] --> MisDeCote: add() pendant un rebuild
    MisDeCote --> MisDeCote: add() d'un point, budget mémoire dépassé ou stop()
    MisDeCote --> [*]: take_rebuilt() au END du rebuild, ou remove()
```

« Mixte » désigne un buffer qui a des points sur disque et en mémoire. Les nouveaux points vont toujours en mémoire ; ceux du disque ne sont lus qu'à la fusion. L'état « MisDeCote » est un buffer marqué `rebuilding` : jamais fusionné, ses points, en mémoire ou sur disque, sont écrits par le stream au END du rebuild (§ 5.1). L'état « Amorce » est un buffer vide qui ne garde que le dernier point fusionné d'un COUNTER ou d'un DERIVE (§ 9.3) et sa date L.

Contenu d'un buffer (`retention_manager::buffer`) :

| Champ | Rôle |
|---|---|
| `params` | Intervalle, `rrd_len`, type : pour recréer le fichier s'il a disparu, et pour le critère de fin d'épisode |
| `memory_points` | Points en mémoire, dans leur ordre d'arrivée |
| `primer` | Amorce d'un COUNTER ou d'un DERIVE |
| `on_disk`, `disk_points` | Fichier `.prot` présent et nombre de points qu'il contient |
| `last_update` | L connu par un refus, 0 si inconnu (§ 4.3) |
| `episode_end`, `newest_time` | L connu au premier point de l'épisode (buffer vide), et date la plus récente des points de l'épisode : pour le critère d'épisode complet |
| `last_activity`, `events_at_activity` | Réception du dernier point (`steady_clock`) et nombre d'événements reçus par le stream à ce moment (§ 8.1) |
| `no_merge_before`, `failure_count`, `last_error` | Délai de réessai après un échec de fusion (§ 9.5) |
| `in_merge`, `rebuilding` | En cours de fusion ; mis de côté par un rebuild |
| `generation` | Change quand le buffer est supprimé puis recréé : une fusion reconnaît ainsi un buffer qui n'est plus le sien |

## 7. Buffers

### 7.1 Mémoire et budget

Les points d'un buffer sont dans un `std::vector<retention_point>` (`memory_points`), au format de la fusion : un merge les **déplace** dans sa requête sans les copier quand le buffer n'a pas de fichier, et seule l'écriture sur disque les convertit en champs `times` et `values`. Le compteur `_memory` suit la **capacité allouée** du vecteur, pas sa taille, plus un forfait de 256 octets par buffer : il est ajusté de la différence de capacité à chaque ajout, et un vecteur double sa capacité quand il est plein. Quand des points quittent la mémoire (écriture sur disque, fusion), le vecteur est remplacé par un vecteur neuf : `clear()` garderait sa capacité et le budget ne se libérerait jamais.

Quand la mémoire des points (`_memory` moins les forfaits) dépasse `retention_buffer_memory_limit`, `_spill_if_needed()` trie les buffers par capacité et ajoute les plus gros à leur fichier, du plus gros au plus petit, jusqu'à redescendre sous **la moitié** de la limite. L'écart d'une demi-limite évite de refaire un tri et une écriture à chaque point dès que la limite est atteinte ; le plus gros d'abord écrit le moins de fichiers pour la mémoire libérée. Les points écrits ne sont pas fusionnés plus tôt : ils comptent pour le seuil de taille et attendent leur critère. Après une écriture ratée, aucune autre n'est tentée pendant 60 s. Les forfaits ne comptent pas dans la limite : écrire un buffer sur disque ne libère pas le sien, et avec beaucoup de buffers (un million de forfaits font 256 Mio), la mémoire ne redescendrait jamais et chaque point déclencherait un tri et une écriture. La mémoire totale vaut donc au plus la limite plus 256 octets par buffer. Une limite inférieure à 1 Mio est refusée à la configuration : les buffers iraient sur disque presque à chaque point.

### 7.2 Fichiers de buffer

Le buffer d'un identifiant a un seul fichier, à côté de son fichier RRD : `<metrics_path>/<metric_id>.prot` ou `<status_path>/<index_id>.prot`. Chaque écriture y **ajoute** un message (`_append_to_disk()`, `O_APPEND`) :

```
<metric_id>.prot = MetricRetentionBatch | MetricRetentionBatch | …
                   interval rrd_len value_type times[] values[] (primer_time primer_value)
```

| Message | Champs | Taille par point |
|---|---|---|
| `MetricRetentionBatch` | `interval`, `rrd_len`, `value_type`, `times` et `values` packed, `primer_time` et `primer_value` `optional` | environ 13 octets |
| `StatusRetentionBatch` | `interval`, `rrd_len`, `times` et `states` packed (un octet par état) | environ 6 octets |

Protobuf relit des messages concaténés comme leur fusion : les champs `repeated` sont mis bout à bout, et pour un scalaire présent, le dernier l'emporte. L'amorce est `optional` : en proto3, un scalaire à 0 n'est pas écrit, et sans la présence explicite une amorce de valeur 0 prendrait la valeur d'une amorce précédente. Un ajout dont l'écriture échoue est annulé en tronquant le fichier à sa taille précédente ; les points restent en mémoire. Le format n'a pas de numéro de version : un champ n'est jamais réutilisé, un nouveau champ prend un nouveau numéro.

### 7.3 Démarrage

Le constructeur du `retention_manager` parcourt `metrics_path` et `status_path` (`_load()`) :

- les `*.rrd.tmp` et `*.rrd.to_merge` laissés par une fusion interrompue sont supprimés (INFO) ;
- chaque `<id>.prot` devient un buffer vide en mémoire, marqué « sur disque », **sans que ses points soient chargés** : `read_header()` parcourt les étiquettes de champ avec un `CodedInputStream`, lit `interval`, lit seulement la longueur du champ packed des valeurs puis la saute. Le nombre de points s'en déduit : 8 octets par valeur d'une métrique, 1 octet par état d'un statut. Le temps de démarrage ne dépend donc pas du volume des buffers, et la mémoire reste bornée même après un arriéré de plusieurs gigaoctets ;
- un fichier dont le contenu ne se décode pas (tronqué, corrompu) est supprimé avec une ERROR qui donne son chemin, sa taille, et le graphe à reconstruire (voir § 7.4) ; un fichier qui ne s'ouvre pas est gardé avec une ERROR, et ignoré jusqu'au prochain démarrage ;
- la dernière activité d'un buffer relu vaut l'heure du démarrage : il n'est pas déclaré « fin d'épisode » d'office, car un arrêt survient souvent en plein arriéré, que le muxer et les pollers reprennent ensuite.

`rrd_len` et le type d'un buffer relu ne sont connus qu'à la fusion, quand le fichier est lu en entier.

### 7.4 Buffer perdu : récupération par rebuild

Un buffer peut être perdu : fichier `.prot` illisible (cbd tué pendant une écriture, troncature ratée sur un disque plein), ou écriture ratée à l'arrêt. Le stream ne tente pas de réparer le fichier : `unified_sql` insère chaque point dans la table `data_bin` au même endroit qu'il crée le `pb_metric` envoyé au RRD (`stream_storage.cc`), donc un point mis en buffer est aussi en base. Un rebuild des graphes du service le récupère. L'ERROR nomme le graphe à reconstruire : la métrique pour un buffer de métrique, l'index pour un buffer de statut.

Limites :

- avec `store_in_data_bin` désactivé, rien n'est en base et les points sont perdus ;
- `data_bin` stocke la valeur en `float` (environ 7 chiffres significatifs) : le rebuild d'un COUNTER ou d'un DERIVE de grande valeur donne des taux approchés ;
- le rebuild est manuel : il faut lire l'ERROR ou remarquer le trou dans le graphe ;
- un statut n'est dans `data_bin` qu'avec une métrique : le buffer de statut d'un service sans perfdata ne se récupère pas ;
- un statut reconstruit est la colonne `status` de `data_bin`, l'état courant (`ss.state()`), alors que le statut écrit en direct est le dernier état HARD (`ss.last_hard_state()`, `stream_storage.cc`) : avec des états SOFT, le statut reconstruit diffère de celui perdu.

## 8. Fusions

### 8.1 Choix du buffer à fusionner

Les fusions se font **une à la fois**. Un buffer est candidat selon quatre critères, dans cet ordre de priorité (`_eligible()`) :

| Critère | Condition | Rôle |
|---|---|---|
| Orphelin | Rien reçu depuis `retention_buffer_orphan_interval` (3600 s) | Filet de sécurité : intervalle long, flux arrêté, buffer relu au démarrage sans trafic |
| Taille | Au moins `retention_merge_samples_threshold` points (2048), mémoire et disque, **et** rien reçu depuis 2 s (`settle_delay`), sauf à 4 fois le seuil | Les graphes se refont par étapes pendant un très long arriéré |
| Épisode complet | Le point le plus récent de l'épisode, plus un intervalle, atteint le L connu au début de l'épisode, **et** rien reçu depuis 2 s (`settle_delay`) | Un arriéré reçu d'un bloc (poller qui se reconnecte) est fusionné dès sa fin, sans attendre 3 intervalles |
| Fin d'épisode | Rien reçu depuis 3 intervalles de la métrique (`activity_threshold`), **et** le stream a reçu d'autres événements depuis | Cas normal : un buffer qui ne grossit plus correspond à un épisode de désordre terminé |

Aucun critère ne s'applique à un buffer en fusion, en rebuild, vide, ou dont le délai de réessai court encore. L'attente de 2 s des critères de taille et d'épisode complet laisse finir une rafale : un arriéré reçu d'un bloc est fusionné en une fois, au lieu d'être coupé au seuil avec une queue qui attendrait la fin d'épisode. Un buffer qui ne se calme jamais (des points plus fréquents que 2 s) est fusionné quand même à 4 fois le seuil, pour borner la mémoire. Un arriéré avec un trou (poller arrêté une partie du temps) n'est jamais complet : il attend la fin d'épisode. La condition sur les autres événements évite qu'une pause de tout le flux (poller déconnecté, `Engine` arrêté) déclare tous les buffers finis d'un coup puis les fasse fusionner une seconde fois à la reprise. Le seuil de taille est indépendant du budget mémoire : une fusion réécrit tout le fichier RRD, son coût dépend de la taille du fichier et non du nombre de points, d'où un seuil de quelques milliers de points (2048 points font un peu plus d'une semaine à 5 min).

```mermaid
flowchart TD
    EV["evaluate()<br/>write(), flush()"] --> B{"fusion postée<br/>ou arrêt ?"}
    B -->|oui| X["rien"]
    B -->|non| C{"candidats en attente<br/>ou parcours dû ?"}
    C -->|non| X
    C -->|oui| POST["_post_job() : _busy = true<br/>tâche postée sur le pool"]
    POST --> RUN["_run_job() sur un thread du pool"]
    RUN --> NJ["_next_job()"]
    NJ --> L{"liste de candidats vide ?"}
    L -->|"oui, parcours dû"| SCAN["_scan() : orphelins (plus anciens d'abord),<br/>gros (plus gros d'abord),<br/>épisodes complets (plus anciens d'abord),<br/>épisodes finis (plus anciens d'abord)"]
    L -->|"oui, sinon"| IDLE["_busy = false"]
    SCAN --> L2{"candidats ?"}
    L2 -->|non| IDLE
    L2 -->|oui| POP
    L -->|non| POP["dépile un candidat"]
    POP --> RE{"existe encore et<br/>critère toujours vrai ?"}
    RE -->|non| L
    RE -->|oui| M["_merge(job)"]
    M --> NEXT{"arrêt demandé ?"}
    NEXT -->|non| POST2["poste la tâche suivante"]
    POST2 --> RUN
    NEXT -->|oui| IDLE
```

- **Évaluation** : `evaluate()` est appelée après chaque événement par `write()`, et par `flush()` que le failover appelle quand la file se vide, puis au repos au plus une fois par seconde. Elle se réduit à un test en O(1), sans verrou quand il n'existe aucun buffer et qu'aucun résumé n'est en attente (`_summary_pending`), ou tant qu'une tâche est postée (`_job_posted`, copie de `_busy` : la tâche poste elle-même la suivante) ; le parcours de tous les buffers n'a lieu qu'au plus toutes les 2 s (`scan_interval`). Un buffer qui atteint le seuil de taille ne déclenche pas de parcours immédiat : il attend de ne plus grossir (`settle_delay`), et le parcours suivant le trouve. Pas de timer dédié.
- **Liste de candidats** : un parcours remplit une liste d'identifiants (jamais de pointeurs), dépilée ensuite. Chaque candidat est revérifié juste avant sa fusion, car il a pu recevoir un point ou disparaître depuis le parcours.
- **Enchaînement** : à la fin d'une fusion, la tâche poste elle-même la suivante, sans attendre le trafic. Une seule tâche existe à la fois (`_busy`) : le pool partagé n'exécute qu'une fusion de cet output à la fois, sans thread dédié.
- Le parcours supprime aussi les buffers qui ne gardent qu'une amorce et sont devenus orphelins.

### 8.2 Exclusion avec les écritures

Une écriture et une fusion du même fichier ne se croisent jamais. La fusion pose `_merging_key` (l'identifiant en cours) sous `_merging_key_m` quand elle commence sur le pool, pas quand elle est postée. Le `merge_guard` du stream prend `_merging_key_m` (`absl::Mutex`, `LockWhen`) quand le fichier visé n'est plus en fusion ; il garde le mutex pendant toute l'écriture, donc une fusion qui commence attend aussi la fin de l'écriture en cours. `_merging_key` est annoté `ABSL_GUARDED_BY(_merging_key_m)` et `merge_guard` est un verrou à portée annoté : clang avec `-Wthread-safety` vérifie que `_merging_key` n'est jamais lu ni écrit hors du verrou.

Le stream ne prend le `merge_guard` que pour un identifiant qui a un buffer. Une fusion ne porte que sur un identifiant qui a un buffer, et seul le stream crée des buffers : sans buffer, aucune fusion de ce fichier ne tourne, et aucune ne peut commencer pendant l'écriture. Une fusion qui vient de finir a renommé son fichier avant de supprimer le buffer sous `_data_m`, que `route()` prend : l'écriture voit le fichier fusionné. `route()` répond donc `write` pour un identifiant sans buffer, écrit sans `merge_guard` ni `set_last_update()`, et `write_with_buffer`, `buffer` ou `duplicate` sinon ; le stream prend alors le `merge_guard` et interroge `route()` de nouveau, car la fusion attendue a pu changer ou supprimer le buffer. Un point d'un identifiant sans buffer ne prend donc qu'un verrou en lecture de `_data_m`, même pendant la fusion d'autres fichiers, et aucun quand il n'existe aucun buffer (`has_buffers()`, compteur atomique `_buffer_count`).

```mermaid
sequenceDiagram
    participant F as thread du failover
    participant P as thread du pool
    participant M as _merging_key_m
    P->>M: _merging_key = k (fusion de k)
    F->>M: merge_guard(k) : _merging_key == k, attente
    Note over F: le stream est bloqué,<br/>les événements suivants restent<br/>dans le muxer, non acquittés
    P->>P: FLUSH, rrd_create --source, fsync, rename
    P->>M: _merging_key = vide, Unlock
    M-->>F: réveil (condition du LockWhen réévaluée)
    F->>F: route, écriture dans le fichier fusionné
    F->>M: fin du merge_guard
```

Le blocage ne survient que si un point vise le fichier pendant sa fusion, et dure au plus le temps restant de cette fusion. Une écriture vers un autre fichier passe sans attendre. L'alternative de garder ces événements en RAM et de les acquitter les perdrait à un arrêt propre.

### 8.3 Arrêt et durée de vie

La tâche de fusion capture `this`, comme le demande `docs/conventions/broker.md` § Streams, endpoints, events pour un objet qui possède des fichiers : le `retention_manager` possède les fichiers `.prot` des buffers, et `stop()` attend la tâche en cours (`_not_busy`) avant de sauver les buffers. Avec `shared_from_this()`, le dernier propriétaire pourrait être cette tâche, et les buffers seraient sauvés sur un thread du pool après leur lecture par le stream suivant.

```mermaid
sequenceDiagram
    participant F as failover
    participant S as stream
    participant R as retention_manager
    participant P as pool
    F->>S: stop()
    S->>R: stop()
    R->>R: _stopping = true
    alt fusion en cours
        R->>R: Await(!_busy), sans limite de temps
        P->>R: fin de la fusion, ne poste rien, _busy = false
    else tâche postée pas encore démarrée
        P->>R: voit _stopping, _busy = false, ne fusionne pas
    end
    loop chaque buffer avec des points en mémoire
        R->>R: _write_to_disk()
    end
    R-->>S: INFO « N retention buffers written to disk »
```

- L'attente n'a pas de limite : une fusion est bornée dans le temps et `rrd_create_r2()` ne s'interrompt pas. Une attente limitée perdrait le lot en cours et, au reload, laisserait l'ancienne fusion renommer un fichier où le nouveau stream écrit déjà.
- Un buffer qui ne contient qu'une amorce n'est pas écrit : sinon, un petit fichier par compteur fusionné.
- Le destructeur du `retention_manager` appelle `stop()` s'il n'a pas été appelé. Dans le stream, `_retention` est déclaré après `_backend` : il est détruit en premier, tant que le backend dont il se sert pour `FLUSH` existe encore.

## 9. La fusion d'un lot

### 9.1 Algorithme

`merge_into_rrd()` (`merge.cc`) fusionne un lot dans son fichier RRD avec librrd, jamais par rrdcached. Le lot réunit les points du fichier `.prot` (s'il existe) et ceux de la mémoire ; il est trié par date (tri stable) et ne garde qu'un point par date, le dernier reçu : `rrd_update` s'arrêterait au premier horodatage non croissant et perdrait les suivants.

```mermaid
flowchart TD
    A["lot : .prot + mémoire<br/>trié, dédoublonné"] --> E{"fichier RRD existe ?"}
    E -->|non| NEW["crée &lt;rrd&gt;.tmp avec les paramètres du buffer<br/>(départ = 1er point − intervalle)<br/>écrit les points, fsync, rename"]
    E -->|oui| FL["flush() : FLUSH rrdcached<br/>(échec → fusion en échec)"]
    FL --> LU["L = rrd_lastupdate_r()<br/>disposition = rrd_info_r()"]
    LU --> SPLIT["partage du lot :<br/>avant L / à L (ignoré, DEBUG) / après L"]
    SPLIT --> BF{"points avant L ?"}
    BF -->|oui| TM["crée &lt;rrd&gt;.to_merge : archive fine seule,<br/>mises à jour de temp_updates()"]
    TM --> TMP["crée &lt;rrd&gt;.tmp : rrd_create_r2<br/>départ = L exact<br/>sources = .to_merge puis &lt;rrd&gt;"]
    TMP --> SY["fsync, mode et groupe du fichier d'origine"]
    SY --> RN["rename &lt;rrd&gt;.tmp → &lt;rrd&gt;"]
    RN --> AF
    BF -->|non| AF["écrit les points après L<br/>dans le fichier"]
    AF --> CL["suppression des temporaires<br/>(aussi en cas d'erreur)"]
```

Points clés :

- **Le lot l'emporte sur le fichier.** `rrd_create --source` prend, pour chaque ligne, la valeur de la première source qui la connaît. Le temporaire du lot est passé en premier : un point en retard remplace une ligne que le fichier avait remplie, par exemple par interpolation sur le heartbeat de 10 intervalles.
- **Départ exact à L.** Le résultat part du `last_update` du fichier, relu par `rrd_lastupdate_r()` après le `FLUSH` et pendant que les écritures vers ce fichier sont bloquées. Avec ce départ, la ligne en cours, la dernière valeur brute (`last_ds`) et les accumulateurs du fichier sont conservés, et le prochain taux d'un COUNTER est juste. Sans départ, le résultat prendrait le `last_update` du temporaire, jusqu'à une heure dans le futur, et les points courants seraient refusés.
- **Points après L** : un point du lot postérieur à L (rebuild, L inconnu au moment du refus) est simplement écrit après le `rename`.
- **Pas de fichier** : s'il a disparu (suppression manuelle, `remove_graph` suivi de points en retard), il est recréé à partir du lot avec les paramètres gardés dans le buffer.
- **`fsync` avant `rename`** : `rrd_create` écrit sans `fsync`. Après une panne de la machine, un `rename` arrivé sur disque avant le contenu laisserait un fichier vide, et tout l'historique de la métrique serait perdu. Le fichier résultat reçoit aussi le mode et le groupe de l'original, pour que rrdcached puisse continuer d'y écrire.
- **Pas de `FORGET`** après la fusion : rrdcached n'a plus rien en attente pour ce fichier après le `FLUSH`, et les écritures sont bloquées jusqu'au `rename`.
- **En cas d'erreur**, le fichier RRD n'est pas touché (le `rename` est la dernière étape avant l'écriture des points postérieurs à L) et les temporaires sont supprimés.

### 9.2 Construction du temporaire

Une fusion naïve perd ou invente des lignes. `temp_updates()` construit les mises à jour du temporaire selon ces règles, vérifiées sur rrdtool 1.7.2 :

| Règle | Raison |
|---|---|
| Archive fine seule dans `.to_merge` | librrd choisit les candidats d'une ligne par source puis par résolution : une archive horaire du temporaire passerait devant les vraies lignes fines du fichier et les écraserait. Le résultat garde ses deux archives ; son archive horaire est recalculée à partir des lignes fines des deux sources |
| Une mise à jour `U` à `t − intervalle` avant tout point situé au moins deux intervalles après le précédent | Une mise à jour vaut pour tout l'intervalle depuis la précédente : sans ce `U`, le heartbeat de 10 intervalles étalerait le point sur le trou qui le précède, et ces valeurs inventées écraseraient les vraies lignes du fichier. Un écart plus court est la gigue des contrôles (61 s pour un intervalle de 60 s), pas un point manquant : un `U` y rendrait inconnu le taux suivant d'un COUNTER ou d'un DERIVE |
| Une mise à jour `U` finale à la fin de l'heure du dernier point (au moins un intervalle après lui) | Une ligne n'est écrite qu'une fois dépassée par une mise à jour : sans ce `U`, le dernier point resterait dans la ligne en cours du temporaire. Placé à la fin de l'heure, il permet aussi à librrd de recalculer l'heure du résultat avec les points fusionnés |
| Départ du temporaire un intervalle avant son premier point (ou avant l'amorce) | Le premier point est accepté et occupe sa propre ligne |

Exemple, intervalle 300 s, L = 10800, lot de trois points en retard :

```
lot              : 9000:a   9300:b   9900:c
.to_merge départ : 8700
mises à jour     : 9000:a   9300:b   9600:U   9900:c   10800:U
                                     └ trou    └ point  └ fin de l'heure de 9900
<rrd>.tmp        : départ 10800 (= L), sources .to_merge puis <rrd>
```

### 9.3 COUNTER et DERIVE : l'amorce

RRD ne stocke que des taux : le taux d'un point COUNTER ou DERIVE se calcule à partir du point précédent. Le premier point d'un lot n'a pas de prédécesseur dans le temporaire, donc son taux est inconnu. Après une fusion réussie d'un COUNTER ou d'un DERIVE, le dernier point fusionné devient l'**amorce** du buffer (`primer`) ; la fusion suivante l'écrit en tête du temporaire, séparée du premier point par un `U` si elle le précède d'au moins deux intervalles (même règle que ci-dessus). L'amorce est gardée à part des points : un buffer qui ne contient qu'elle ne déclenche aucune fusion, et elle n'est écrite dans le `.prot` qu'avec des points. Elle disparaît quand le buffer devient orphelin.

### 9.4 Après la fusion

```mermaid
flowchart TD
    R["résultat de merge_into_rrd()"] --> G{"buffer encore là,<br/>même génération ?"}
    G -->|non| DROP["rien : le buffer a été supprimé<br/>(remove, rebuild), ses points avec"]
    G -->|oui| OK{"succès ?"}
    OK -->|oui| S1["compteurs de fusion, échecs remis à 0<br/>.prot supprimé<br/>amorce = dernier point (COUNTER, DERIVE)"]
    S1 --> S2{"plus de point,<br/>pas d'amorce ?"}
    S2 -->|oui| ER["buffer supprimé :<br/>fin de l'épisode, L oublié"]
    S2 -->|non| KEEP["buffer gardé avec L"]
    OK -->|non| F1["points de mémoire remis en tête<br/>puis écrits dans le .prot<br/>délai de réessai, échec compté"]
```

Si le buffer a été supprimé avant que la fusion commence, la fusion ne fait rien. S'il est supprimé pendant (`remove_graph`, START d'un rebuild), la suppression attend la fin de la fusion sous le `merge_guard`, puis supprime le fichier fusionné ; aucun fichier n'est recréé par le `rename`.

### 9.5 Échecs

Causes possibles : fichier RRD corrompu, droits, disque plein, `FLUSH` rrdcached en échec. Un buffer en échec n'est jamais abandonné : son délai de réessai part de 120 s (`retry_delay`) et double à chaque échec consécutif jusqu'à 3600 s (`max_retry_delay`) : 120, 240, 480, 960, 1920, puis 3600 s. Il revient à zéro après un succès. Le buffer reprend donc seul quand la cause disparaît ; un fichier corrompu ne coûte qu'une tentative par heure, jusqu'au rebuild qui le supprime. Les points de mémoire d'une fusion en échec sont ajoutés tout de suite au fichier `.prot`, à la suite de ceux du disque, qui y sont restés : un plantage avant la fusion suivante ne les perd pas, et un buffer en échec n'occupe plus de mémoire. Si cette écriture échoue aussi (disque plein), ils restent en mémoire. Les nouveaux points en retard continuent d'aller au buffer, borné par le budget mémoire. Un fichier `.prot` dont le contenu ne se décode pas au moment de la fusion est supprimé avec une ERROR, et la fusion continue avec les points de la mémoire. Un fichier `.prot` qui ne s'ouvre pas (trop de fichiers ouverts, droits) est gardé : la fusion échoue et est réessayée comme les autres.

## 10. Concurrence

| Thread | Exécute |
|---|---|
| Thread du failover de l'output | `write()`, `flush()`, `stop()`, `update()` du stream : aiguillage, écriture directe, rebuild, suppression, `evaluate()`, écriture des buffers sur disque (budget, arrêt) |
| Un thread du pool asio partagé (`common::pool`) | `_run_job()` : choix et exécution d'une fusion, puis publication de la suivante ; une seule tâche par output à la fois |

| Verrou | Protège |
|---|---|
| `retention_manager::_data_m` (`absl::Mutex`) | Table des buffers, compteur de mémoire, `_busy`, `_stopping`, candidats, statistiques. Jamais tenu pendant `merge_into_rrd()` ; tenu pendant l'écriture d'un `.prot` (budget, arrêt, fusion en échec) et la lecture d'un `.prot` par `take_rebuilt()` |
| `_merging_key_m` (`absl::Mutex`) | Identifiant en cours de fusion (`_merging_key`) ; tenu par le `merge_guard` pendant toute une écriture du stream, si l'identifiant a un buffer |
| `cached::_socket_m` | Socket rrdcached, partagée entre le stream (`UPDATE`) et la fusion (`FLUSH`) |

## 11. Exploitation

### 11.1 Journaux

Logger `rrd`.

| Niveau | Message | Quand |
|---|---|---|
| ERROR | `RRD: ignored update error in file '…': time … is the last update time of the file` | Doublon exact du dernier point, à chaque doublon. Fait échouer le teardown des tests Robot |
| WARNING | `RRD: late point at … for '…', older than its last update …: buffered for merge` | Premier point en retard d'un épisode |
| WARNING | `RRD: late point at … for '…', the last update of the file can't be read in the refusal: buffered for merge` | Refus dont la date ne peut pas être lue |
| ERROR | `RRD: failed to update value in file '…': …` | Autre erreur d'écriture : point perdu |
| DEBUG | `RRD: late point at … for '…' buffered` | Point suivant d'un épisode, sans tentative d'écriture |
| DEBUG | `RRD: … points merged into '…' in … ms` / `RRD: merge into '…' failed: …` | Chaque fusion |
| INFO | `RRD: … retention merges done (… points, … ms on average), … buffers waiting` | Synthèse, au plus toutes les 10 min, s'il y a eu des fusions |
| ERROR | `RRD: … retention buffers can't be merged into their RRD file (…), last error: …` | Synthèse des échecs, au plus toutes les 10 min, jusqu'à 10 fichiers cités |
| INFO | `RRD: all the retention buffers can be merged again` | Fin des échecs |
| INFO | `RRD: … retention buffers found on disk` / `RRD: … retention buffers written to disk` | Démarrage, arrêt |
| INFO | `RRD: removing '…' left by an interrupted merge` | Démarrage |
| ERROR | `RRD: retention buffer '…' (… bytes) is unreadable, it is removed: …` | Fichier `.prot` dont le contenu ne se décode pas ; le message nomme le graphe à reconstruire |
| ERROR | `RRD: cannot open retention buffer '…': …, it is ignored until the next start` | Fichier `.prot` qui ne s'ouvre pas au démarrage ; il est gardé |
| WARN | `RRD: 'ignore_update_errors' of endpoint '…' is no longer used, it can be removed` | Configuration qui donne encore cette clé, à la création de l'endpoint |
| WARN | `RRD: cannot remove retention buffer '…', it is emptied: …` | Fichier `.prot` dont les points sont fusionnés ou abandonnés et qui ne peut pas être supprimé ; vidé, il est supprimé au démarrage suivant |
| ERROR | `RRD: cannot remove nor empty retention buffer '…': …, its points will be merged again` | Idem, et le fichier ne peut pas non plus être vidé : ses anciens points reviennent à la fusion, au rebuild ou au démarrage suivants |
| ERROR | `RRD: … retention buffers (… points) could not be written to disk, …` | Arrêt : buffers non écrits (disque plein, droits), points à récupérer par un rebuild |
| ERROR | `RRD: could not open/stat/write/truncate retention buffer '…'` | Écriture d'un `.prot` ratée |
| DEBUG | `RRD: memory limit of the retention reached, … buffers written to disk, … bytes left in memory` | Budget mémoire dépassé |

Les fusions sont en DEBUG et les échecs regroupés : un arriéré d'une semaine sur 100 000 métriques ou un disque plein produiraient sinon des centaines de milliers de lignes.

### 11.2 Statistiques

Ajoutées à celles de l'endpoint (`stream::statistics()`) :

| Clé | Valeur |
|---|---|
| `retention_buffers` | Nombre de buffers |
| `retention_memory` | Mémoire comptée pour les buffers, en octets |
| `retention_merges` | Fusions réussies depuis le démarrage |
| `retention_merged_points` | Points fusionnés depuis le démarrage |
| `retention_merge_average_ms` | Durée moyenne d'une fusion |
| `retention_failing_buffers` | Buffers dont la dernière fusion a échoué |

## 12. Limites acceptées

- **Services passifs** : un point fusionné ne couvre que son propre intervalle, alors qu'écrit en direct il aurait couvert tout l'écart depuis le point précédent (jusqu'à 10 intervalles). Aucun point n'est perdu.
- **Premier point d'un épisode COUNTER ou DERIVE** : sans amorce, son taux est inconnu et ne peut pas être reconstruit ; une ligne de taux reste vide par épisode et par compteur. De même si `cbd` redémarre entre deux fusions d'un arriéré et qu'aucun point n'arrive avant : l'amorce n'a pas été écrite.
- **Heure en cours dans le fichier** : si le dernier point fusionné tombe dans l'heure que le fichier n'a pas terminée, l'accumulateur horaire du résultat vient du fichier seul. L'archive fine est exacte ; l'écart ne se voit que dans les graphes à longue période. Le critère de fin d'épisode (3 intervalles) protège l'archive fine du même problème : ne pas le descendre sous un intervalle.
- **Détecteur de doublons** : seul le doublon de L est signalé ; un doublon plus ancien est fusionné sans log propre.
- **Coût disque** : chaque fusion réécrit tout le fichier (environ 450 Ko pour 180 jours à 5 min), sans cadencement. Les statistiques permettent de surveiller la charge ; une pause proportionnelle à la durée de la fusion précédente serait la première parade.
- **Plantage** : les points en mémoire sont perdus, comme ceux des files du muxer et de rrdcached ; ceux d'une fusion en échec sont déjà sur disque (§ 9.5).
- **Dernière mise à jour dans le futur** : si L est dans le futur (horloge d'un poller en avance, `rrdtool update` d'un autre outil), chaque point courant est en retard. Aucun critère ne se déclenche normalement : le buffer reçoit un point par intervalle, et l'épisode n'est complet que quand l'heure rattrape L. Le graphe reste figé jusqu'à ce moment, ou jusqu'à ce que le buffer atteigne `retention_merge_samples_threshold` points (34 h à 1 min avec 2048), puis le cycle recommence. Aucun point n'est perdu. Si la date future vient d'un autre outil, un rebuild du graphe recrée le fichier depuis la base et corrige L ; si elle vient d'un poller, le point futur est aussi en base, et seule la correction de son horloge suivie de l'attente de L met fin au retard.
- **Horloge qui recule** : le failover n'appelle plus `flush()` au repos tant qu'elle n'a pas rattrapé son prochain délai ; les fusions attendent alors le trafic.
- **Rebuild interrompu** par l'arrêt de `cbd` : il ne reprend pas.

## 13. Tests

Tests unitaires (`broker/rrd/test/`, dans `ut_broker`) :

| Fichier | Suite | Couvre |
|---|---|---|
| `merge.cc` | `rrd_merge_test`, `rrd_merge_format_test` | Construction du temporaire, priorité du lot, départ exact, COUNTER et DERIVE, formats de valeur |
| `retention_manager.cc` | `rrd_retention_manager_test` | Aiguillage, budget mémoire, fichiers `.prot` et lecture des en-têtes, choix des fusions avec horloge injectable, échecs et réessais, arrêt |
| `stream_retention.cc` | `rrd_stream_retention_test` | Le stream de bout en bout : doublon, point en retard, rebuild, suppression, événements BBDO 2 |
| `rrd.cc`, `lib.cc`, `cached.cc`, `factory.cc`, `exceptions.cc` | `Rrd`, `RRDLib`, `RRDCached`, `RRDFactory`, `RrdExceptions` | Backends, configuration |

```bash
(cd build && tests/ut_broker --gtest_filter='rrd_*:RRD*:Rrd*')
```

Tests Robot : `tests/broker-engine/rrd.robot` (écriture, rebuild, suppression), `rrdcached.robot` (rebuild et suppression avec rrdcached), `rrd-from-db.robot` et `rrdcached-from-db.robot` (suppression par la requête du PHP, avec librrd et rrdcached), et `tests/broker-engine/rrd-retention.robot` (BERRDLATE1 avec librrd, BERRDLATE2 avec rrdcached, BERRDDUP1 pour le doublon, BERRDRESTART1 pour l'écriture des buffers à l'arrêt et leur fusion après redémarrage, BERRDSPILL1 pour l'écriture des buffers sur disque quand la limite mémoire est atteinte, puis leur fusion). `unified_sql` écarte un statut plus ancien que le précédent de son service, si bien qu'un résultat en retard n'atteint jamais la sortie RRD : les points en retard de ces tests viennent de fichiers RRD mis à jour par un autre outil.
