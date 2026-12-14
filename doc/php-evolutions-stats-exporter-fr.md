# Évolutions PHP — sortie Broker `stats_exporter`

<!-- TOC -->
* [Évolutions PHP — sortie Broker `stats_exporter`](#évolutions-php--sortie-broker-stats_exporter)
* [Introduction](#introduction)
* [Évolution 1 — Un nouveau type de sortie : `stats_exporter`](#évolution-1--un-nouveau-type-de-sortie--stats_exporter)
  * [En bref](#en-bref)
  * [Paramètres de la sortie](#paramètres-de-la-sortie)
    * [`endpoint`](#endpoint)
    * [`encryption`](#encryption)
    * [`certificate`, `private_key`](#certificate-private_key)
    * [`ca_certificate`](#ca_certificate)
    * [`ca_name`](#ca_name)
    * [`compression`](#compression)
    * [`keepalive_interval`](#keepalive_interval)
    * [`export_interval`](#export_interval)
    * [`export_timeout`](#export_timeout)
    * [`stale_after`](#stale_after)
    * [`forget_after`](#forget_after)
  * [Ce que PHP ne doit pas exposer](#ce-que-php-ne-doit-pas-exposer)
  * [Configuration générée](#configuration-générée)
  * [Où dans centreon-web](#où-dans-centreon-web)
  * [Contrôles avant génération](#contrôles-avant-génération)
  * [Récapitulatif de qui a besoin de quoi](#récapitulatif-de-qui-a-besoin-de-quoi)
* [Évolution 2 — Où la sortie peut être déclarée](#évolution-2--où-la-sortie-peut-être-déclarée)
  * [La règle](#la-règle)
  * [Une sortie par collecteur](#une-sortie-par-collecteur)
  * [Le nom de la sortie](#le-nom-de-la-sortie)
  * [Le collecteur](#le-collecteur)
* [Évolution 3 — Seulement avec un Broker qui livre le module](#évolution-3--seulement-avec-un-broker-qui-livre-le-module)
  * [Le module est un paquet optionnel](#le-module-est-un-paquet-optionnel)
  * [Ce que Broker fait d'une sortie qu'il ne peut pas créer](#ce-que-broker-fait-dune-sortie-quil-ne-peut-pas-créer)
  * [La règle pour PHP](#la-règle-pour-php)
  * [Laissées en l'état](#laissées-en-létat)
  * [Compatibilité](#compatibilité)
<!-- TOC -->

---

# Introduction

Ce document rassemble les changements que l'**interface web PHP** doit apporter
pour qu'un administrateur puisse déclarer la nouvelle sortie Broker
`stats_exporter`, qui envoie la santé de Broker et de ses pollers à un collecteur
OpenTelemetry. La sortie elle-même est décrite dans
[Broker stats_exporter output](../broker/doc/doc-stats-exporter.md) (configuration,
métriques, alertes) et, pour les développeurs, dans
[stats_exporter module](../broker/stats_exporter/README.md).

Il couvre les évolutions suivantes :

1. **Un nouveau type de sortie dans le formulaire de configuration de Broker**,
   `stats_exporter`, avec ses paramètres, les champs que PHP ne doit pas exposer et
   les contrôles à faire avant de le générer.
2. **Où la sortie peut être déclarée** : dans les configurations `cbd` (central,
   `central-rrd`, Remote Server), pas dans une configuration de module Engine.
3. **Seulement avec un Broker qui livre le module** : `15-stats_exporter.so` est un
   paquet optionnel ; un Broker qui ne l'a pas refuse toute la configuration.

Les deux premières évolutions sont livrées ensemble. La troisième décide quand PHP
peut proposer la sortie et doit être livrée avec elles.

Les numéros de ligne ci-dessous se réfèrent à centreon-web au commit `8aa3f0270b`.

---

# Évolution 1 — Un nouveau type de sortie : `stats_exporter`

## En bref

**Avant.** La santé d'une plateforme Centreon (pollers connectés, heartbeats, files
de Broker, connexions SQL) n'est visible que dans l'interface Centreon elle-même ou
en lisant les fichiers de statistiques de Broker. Rien ne l'envoie à une pile de
supervision externe.

**Désormais.** Broker a une sortie de type `stats_exporter`. Déclarée dans une
configuration `cbd`, elle exporte toutes les `export_interval` secondes la santé de
ce Broker et des pollers qu'il reçoit, en métriques OTLP sur gRPC, vers un
collecteur choisi par l'administrateur (OpenTelemetry Collector, Grafana Alloy,
récepteur OTLP de Prometheus…).

**Impact pour PHP.** La sortie n'existe pas dans le formulaire de configuration de
Broker : un administrateur ne peut pas la déclarer, sauf à modifier à la main le
JSON généré.

**À faire.** Ajouter le type et ses champs à la base de configuration (installation
et mise à jour), comme décrit dans [Où dans centreon-web](#où-dans-centreon-web).
Le générateur n'a pas à changer ([Configuration générée](#configuration-générée)).

**Ce qui ne change pas.** Les sorties existantes, le logger `stats` (déjà dans
`cb_log`), le fichier de statistiques de Broker (`json_fifo`, généré quand les
statistiques sont activées).

## Paramètres de la sortie

Tous les paramètres ci-dessous sont des clés de l'objet de la sortie, dans le
tableau `output` de `centreonBroker`, exactement comme les clés des autres sorties.
Broker lit les nombres et les booléens écrits en chaînes, ce qu'écrit le générateur.

### `endpoint`

* **Type :** chaîne `hôte:port`
* **Défaut :** aucun — **obligatoire** : Broker refuse la configuration sans lui
  (`stats_exporter: no 'endpoint' defined for endpoint '<name>'`).
* **Signification :** adresse du collecteur qui reçoit les métriques en OTLP/gRPC.
* **Impact pour PHP :** un champ texte obligatoire. Sur un central, le port **4317**
  est en général pris par le serveur OpenTelemetry d'Engine : le texte d'aide doit
  le dire, et la documentation proposer un autre port (les exemples utilisent 5317).

### `encryption`

* **Type :** booléen (`yes` / `no`, comme l'écrivent les boutons radio des flux BBDO)
* **Défaut :** `no`
* **Signification :** TLS entre Broker et le collecteur.
* **Effet :** à `yes`, Broker lit les fichiers désignés par `certificate`,
  `private_key` et `ca_certificate` **au chargement de la configuration**. Un
  fichier illisible fait refuser la configuration par Broker. À `no`, ces trois clés
  sont ignorées.

### `certificate`, `private_key`

* **Type :** chaîne (chemin absolu d'un fichier PEM sur le serveur de Broker)
* **Défaut :** vide
* **Signification :** certificat et clé client, pour un collecteur qui exige un TLS
  mutuel. Optionnels : un collecteur qui ne fait vérifier que son propre certificat
  n'en a pas besoin.
* **Impact pour PHP :** les chemins sont lus **sur le serveur qui exécute Broker**,
  par l'utilisateur `centreon-broker`. Broker les lit une fois : un certificat
  renouvelé sur place sous le même chemin n'est pris en compte qu'au redémarrage
  suivant de `cbd` (un rechargement garde la sortie telle quelle quand ses
  paramètres n'ont pas changé).

### `ca_certificate`

* **Type :** chaîne (chemin absolu d'un fichier PEM)
* **Défaut :** vide — le magasin de confiance du système est utilisé (défaut de gRPC).
* **Signification :** certificat de l'autorité qui a signé le certificat du
  collecteur, ou ce certificat lui-même quand il est autosigné.

### `ca_name`

* **Type :** chaîne
* **Défaut :** vide
* **Signification :** nom attendu dans le certificat du collecteur, quand il diffère
  de l'hôte de `endpoint`.

### `compression`

* **Type :** booléen (`yes` / `no`)
* **Défaut :** `no`
* **Signification :** compression gRPC des exports.

### `keepalive_interval`

* **Type :** entier, secondes
* **Défaut :** `30`
* **Signification :** keepalive gRPC du canal vers le collecteur.

### `export_interval`

* **Type :** entier, secondes, **> 0**
* **Défaut :** `30`
* **Signification :** délai entre deux exports. Chaque export est un instantané :
  rien n'est mis en attente entre deux exports.

### `export_timeout`

* **Type :** entier, secondes, **> 0**
* **Défaut :** `10`
* **Signification :** échéance d'un export. Un seul export est en cours à la fois :
  un `export_timeout` supérieur à `export_interval` fait sauter des exports à Broker
  tant que le collecteur est lent.

### `stale_after`

* **Type :** entier, secondes, **> 0**
* **Défaut :** `90`
* **Signification :** un poller dont Broker n'a reçu aucun heartbeat depuis ce délai
  est déclaré `stale`.
* **Impact pour PHP :** un poller envoie un heartbeat toutes les
  `instance_heartbeat_interval` secondes (paramètre d'Engine, déjà dans le
  formulaire d'Engine, 30 par défaut). Un `stale_after` inférieur à cet intervalle
  déclare tous les pollers `stale` ; le texte d'aide doit conseiller au moins trois
  intervalles.

### `forget_after`

* **Type :** entier, secondes, `0` permis
* **Défaut :** `604800` (7 jours) ; `0` garde les pollers indéfiniment
* **Signification :** un poller dont Broker n'a plus de nouvelles depuis ce délai,
  et qui n'a aucune connexion avec lui, est oublié. Un poller supprimé de la
  configuration cesse ainsi d'être compté en mauvaise santé après ce délai.

## Ce que PHP ne doit pas exposer

* **Les filtres** (`category`, `event`) : Broker impose les événements que reçoit
  cette sortie (Instance et InstanceStatus) et ignore tout filtre. Le type ne doit
  pas être relié aux champs `category` ou `event` des autres sorties.
* **`cache`** : Broker active toujours le cache persistant de cette sortie, où il
  garde les pollers qu'il connaît, quelle que soit la valeur.

## Configuration générée

Le générateur `www/class/config-generate/broker.class.php` écrit chaque champ d'une
sortie en chaîne sous son `fieldname` (`:395`), saute un champ vide (`:374`) et ne
transforme en filtres que `category` et `event` (`:381`). C'est tout ce dont la
sortie a besoin : **aucun changement dans le générateur**. Un champ optionnel vide
n'est pas écrit, et Broker applique alors son défaut.

Avec les boutons radio sur leur valeur par défaut, une sortie déclarée avec son seul
endpoint est générée ainsi :

```json
{
  "name": "central-stats-exporter",
  "type": "stats_exporter",
  "endpoint": "127.0.0.1:5317",
  "encryption": "no",
  "compression": "no"
}
```

`cleanBbdoStreams()` (`:569`) n'a pas à retirer les chemins TLS quand `encryption`
vaut `no` : Broker les ignore dans ce cas.

## Où dans centreon-web

Le formulaire de Broker est piloté par les tables `cb_*`. La sortie demande :

| Table | Contenu | Installation (`www/install/insertBaseConf.sql`) |
|---|---|---|
| `cb_type` | `(38, 'Stats exporter (OpenTelemetry)', 'stats_exporter', 21)` — module 21 comme `event_script` ; Broker charge son module d'après le type, pas d'après cette liste | `:544`, après `(37, 'Run script on event', …)` (`:565`) |
| `cb_tag_type_relation` | `(1, 38, 0)` — tag 1 (sortie) ; `0` : plusieurs sorties permises, voir [Une sortie par collecteur](#une-sortie-par-collecteur) | `:810`, après `(1, 37, 0)` (`:830`) |
| `cb_field` | nouveaux champs : `endpoint` (text), `ca_name` (text, avec sa propre description : celle qui existe nomme le champ « Server address »), `keepalive_interval`, `export_interval`, `export_timeout`, `stale_after`, `forget_after` (int) | `:656` |
| `cb_type_field_relation` | les nouveaux champs, plus les champs TLS existants des flux BBDO gRPC : `encryption` (82), `private_key` (83), `certificate` (84), `compression` (85) de `bbdo_server`, `ca_certificate` (94) de `bbdo_client`. Seul `endpoint` est obligatoire. Le hook `bbdoStreams` de `bbdo_server` (afficher la clé et le certificat quand `encryption = yes`) peut être repris | `:1002`, après `(37, 101, 0, 2)` (`:997`) |

`encryption` (82) et `compression` (85) gardent leur défaut `no` de `cb_list` (`:682`).

**Mise à jour** — `www/install/php/Update-next.php:37`. Sur une plateforme mise à
jour, les ids ne sont pas fixes : la mise à jour retrouve le type par son
`type_shortname`, les champs partagés par leur type BBDO (leur `fieldname` n'est pas
unique dans `cb_field`), et ne crée que ce qui manque, pour pouvoir être rejouée.

## Contrôles avant génération

Broker refuse **toute** la configuration d'un `cbd` quand une de ses sorties est
invalide ([Ce que Broker fait d'une sortie qu'il ne peut pas créer](#ce-que-broker-fait-dune-sortie-quil-ne-peut-pas-créer)).
PHP doit donc refuser, dans le formulaire, ce que Broker refuserait :

| Champ | Contrôle | Message de Broker sinon |
|---|---|---|
| `endpoint` | non vide, `hôte:port` | `stats_exporter: no 'endpoint' defined for endpoint '<name>'` |
| `export_interval`, `export_timeout`, `stale_after` | entier > 0 | `stats_exporter: '<key>' must be > 0 for endpoint '<name>'` |
| champs entiers | chiffres seulement | `stats_exporter: '<key>' must be numeric for endpoint '<name>'` |
| `certificate`, `private_key`, `ca_certificate` | chemin absolu (l'existence ne se vérifie que sur le serveur de Broker) | `stats_exporter: cannot read '<key>' for endpoint '<name>': …` |

Conseils plutôt que contrôles : `export_timeout` inférieur à `export_interval`,
`stale_after` d'au moins trois fois l'`instance_heartbeat_interval` des pollers.

## Récapitulatif de qui a besoin de quoi

| Capacité | Paramètre(s) que PHP doit renseigner | Défaut si vide |
|---|---|---|
| Envoyer les métriques | `endpoint` | — (obligatoire) |
| TLS | `encryption`, `ca_certificate`, `ca_name` ; `certificate` + `private_key` pour un TLS mutuel | pas de TLS, magasin de confiance du système |
| Réglage du transport | `compression`, `keepalive_interval` | pas de compression, 30 s |
| Rythme des exports | `export_interval`, `export_timeout` | 30 s, 10 s |
| Santé des pollers | `stale_after`, `forget_after` | 90 s, 7 jours |

---

# Évolution 2 — Où la sortie peut être déclarée

## La règle

Chaque sortie `stats_exporter` exporte **le Broker qui l'exécute** et les pollers
**que ce Broker reçoit**. L'endroit où elle est déclarée décide donc de ce qui est
vu :

| Configuration Broker | La déclarer ? | Ce qu'elle exporte |
|---|---|---|
| `cbd` central (`central-broker-master`) | **oui**, le cas principal | le Broker central, chaque poller qui lui est connecté, les pollers derrière un Remote Server par leurs heartbeats |
| `central-rrd` | optionnel | le seul Broker RRD (ses endpoints, ses statistiques RRD) ; il ne compte aucun poller |
| `cbd` d'un Remote Server | optionnel | le Broker du Remote Server et les pollers qui lui sont connectés |
| module Engine (`central-module`, modules des pollers) | **non** | ni conçu ni testé pour : le module décrit un `cbd` et les pollers qu'il reçoit |

```mermaid
flowchart LR
    classDef broker fill:#4a90d9,color:#fff;
    classDef out fill:#e2725b,color:#fff;
    classDef no fill:#ccc,color:#333;

    P1["Poller<br/>Engine + module"]:::no
    P2["Poller<br/>Engine + module"]:::no
    RS["cbd du Remote Server"]:::broker
    C["cbd central<br/>central-broker-master"]:::broker
    R["central-rrd"]:::broker
    COL["Collecteur OpenTelemetry"]:::out

    P1 -- "BBDO" --> C
    P2 -- "BBDO" --> RS
    RS -- "BBDO" --> C
    C -- "BBDO" --> R
    C -. "stats_exporter" .-> COL
    RS -. "stats_exporter (optionnel)" .-> COL
    R -. "stats_exporter (optionnel)" .-> COL
```

Les configurations qui exécutent `cbd` sont celles liées au service `cbd`
(`cfg_centreonbroker.daemon = 1`). PHP ne devrait proposer la sortie que dans
celles-là, ou au moins avertir quand elle est ajoutée à une configuration de module
Engine.

## Une sortie par collecteur

Plusieurs sorties `stats_exporter` dans une même configuration Broker sont permises
(`cb_type_uniq = 0`), ce qui permet à un Broker d'alimenter deux collecteurs. Deux
sorties vers le **même** collecteur lui envoient en revanche deux fois les mêmes
séries, depuis la même ressource (`service.instance.id` est le nom du Broker). Le
formulaire n'a pas besoin de l'interdire, mais la documentation doit le dire.

## Le nom de la sortie

Broker garde les pollers qu'il connaît dans le cache persistant de la sortie,
`<cache_directory>/<nom du broker>.cache.<nom de la sortie>`, pour qu'un poller
toujours arrêté après un redémarrage de `cbd` soit toujours signalé. **Renommer la
sortie** démarre un nouveau cache, vide : un poller arrêté à ce moment-là n'est plus
signalé jusqu'à ce qu'il se reconnecte. Rien à faire dans PHP, mais le nom ne doit
pas changer sans raison.

## Le collecteur

Centreon ne fournit pas le collecteur : l'administrateur l'installe et ouvre le port
entre le serveur de Broker et le collecteur. Sur un central, le serveur
OpenTelemetry d'Engine écoute en général sur 4317 (voir [`endpoint`](#endpoint)).

---

# Évolution 3 — Seulement avec un Broker qui livre le module

## Le module est un paquet optionnel

La sortie est implémentée par `15-stats_exporter.so`, livré par le paquet
**`centreon-broker-stats-exporter`**. Aucun autre paquet de Broker n'en dépend : un
serveur où il n'est pas installé, ou un Broker antérieur à cette évolution, n'a pas
le module.

## Ce que Broker fait d'une sortie qu'il ne peut pas créer

Sans le module, aucune fabrique ne reconnaît le type : Broker journalise
`modules: could not load module '…15-stats_exporter.so'`, puis
`endpoint applier: no matching type found for endpoint '<name>'`, et toute la
configuration est refusée :

* **au démarrage**, `cbd` s'arrête (`Error during cbd exit: …`) ; le watchdog le
  relance, et il s'arrête de nouveau ;
* **au rechargement**, `cbd` garde sa configuration précédente
  (`main: configuration update could not succeed, reloading previous configuration`) :
  les autres changements de l'export ne sont pas appliqués non plus.

Un paramètre invalide ([Contrôles avant génération](#contrôles-avant-génération)) a
le même effet.

## La règle pour PHP

* Ne proposer la sortie, ou au moins ne la générer, que pour un poller dont la
  version est la première qui livre le module ou une version ultérieure. Le
  générateur a déjà le modèle : `getPollerVersion()`
  (`www/class/config-generate/broker.class.php:222`) et la version minimale du
  logger `event_script` (`:39`, utilisée en `:333`). La version à retenir est la
  première version de Centreon Collect qui livre `centreon-broker-stats-exporter`,
  **à confirmer à la livraison** (la branche de développement est en 27.01.0).
* Faire de l'installation de `centreon-broker-stats-exporter` une étape de la
  procédure du serveur où la sortie est déclarée : le contrôle de version ne voit
  pas si le paquet est installé.

## Laissées en l'état

* **Le logger `stats`** : déjà dans `cb_log` (id 17), c'est le logger de cette
  sortie.
* **L'ancienne clé de premier niveau `stats_exporter`** de `centreonBroker`
  (exportateur de 2023, supprimé) : Broker l'ignore avec un avertissement. PHP ne
  l'a jamais générée : rien à retirer.
* **Les statistiques de Broker** (objet `stats`, `json_fifo`) : sans rapport avec
  cette sortie.

## Compatibilité

| PHP | Broker | Résultat |
|---|---|---|
| sans cette évolution | avec le module | rien ne change : la sortie ne peut pas être déclarée |
| avec cette évolution | avec le module et le paquet installé | la sortie fonctionne |
| avec cette évolution | plus ancien, ou paquet absent | si PHP génère la sortie, `cbd` refuse la configuration (voir plus haut) : c'est ce qu'empêche le contrôle de version de [La règle pour PHP](#la-règle-pour-php) |
