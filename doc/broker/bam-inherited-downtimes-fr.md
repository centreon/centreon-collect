# Downtimes des BA et downtimes hérités

Ce document explique comment le module BAM de `Broker` suit les downtimes des services, des KPI et des BA, comment un BA hérite d'un downtime de ses KPI, et ce qui se passe quand `Engine` ou `Broker` s'arrête, redémarre ou se recharge. Il décrit le fonctionnement après le correctif de MON-212913 (plan : [`doc/mon-212913-bam-downtime-plan-fr.md`](../mon-212913-bam-downtime-plan-fr.md)).

Version anglaise : [`inherited-downtimes-en.md`](inherited-downtimes-en.md).

## 1. Vue d'ensemble

Un BA est publié dans `Engine` comme un service virtuel `ba_<id>` de l'hôte `_Module_BAM_<poller_id>`, où `poller_id` est celui du `cbd` central. Il peut être en downtime pour deux raisons :

- **son propre downtime** : un utilisateur a posé un downtime sur le service virtuel `ba_<id>` ;
- **un downtime hérité** : le BA est configuré en `inherit` et tous ses KPI en erreur sont en downtime. BAM demande alors à `Engine`, par une commande externe, de poser un downtime sur le service virtuel.

```mermaid
flowchart LR
  subgraph Engine["Engine (poller)"]
    S1["service A"]
    S2["service B"]
    V["service virtuel ba_1<br/>hôte _Module_BAM_1"]
    CB["cbmod"]
  end
  subgraph Broker["cbd central"]
    US["unified_sql<br/>(table downtimes)"]
    subgraph BAM["module BAM"]
      MS["monitoring_stream"]
      SB["service_book"]
      K1["KPI A"]
      K2["KPI B"]
      BA["BA 1"]
      RS["reporting_stream"]
    end
  end
  S1 & S2 & V --> CB
  CB -- "pb_downtime, pb_service_status,<br/>pb_instance, pb_instance_configuration" --> MS
  CB --> US
  MS --> SB
  SB -- "downtime_update()" --> K1 & K2
  SB -- "downtime_update()<br/>(downtimes posés sur le BA)" --> BA
  K1 & K2 -- "notify_parents_of_change()" --> BA
  BA -- "pb_inherited_downtime" --> MS
  MS -- "SCHEDULE_SVC_DOWNTIME /<br/>DEL_SVC_DOWNTIME_FULL" --> Engine
  BA & K1 & K2 -- "événements" --> RS
```

## 2. Les acteurs

| Acteur | Rôle |
|---|---|
| `cbmod` (dans `Engine`) | envoie à `Broker` les downtimes, les statuts, et l'état de l'instance (`pb_instance` à l'arrêt et au démarrage, `pb_instance_configuration` en fin de chargement) |
| `unified_sql` | écrit la table `downtimes` de la base storage |
| `monitoring_stream` | point d'entrée de BAM : convertit les événements BBDO 2 (`bbdo2_to_bbdo3()`), les passe à `service_book`, transforme les `pb_inherited_downtime` en commandes externes |
| `service_book` | garde, **par service**, la liste des downtimes en cours, l'état de chaque instance `Engine`, et les downtimes que BAM a posés ; prévient ses écouteurs (KPI, BA) seulement quand un service entre ou sort de downtime |
| `kpi_service` | KPI d'un service ; ne sait que « mon service est en downtime ou non » |
| `ba` | BA ; combine son propre downtime et son downtime hérité, calcule l'héritage, se réconcilie avec `Engine` |
| `reporting_stream` | écrit les événements de BA et de KPI (`mod_bam_reporting_ba_events`…) lus par les rapports de disponibilité |

Les fichiers : `broker/bam/src/service_book.cc`, `ba.cc`, `kpi_service.cc`, `monitoring_stream.cc`, `broker/core/src/bbdo2_to_bbdo3.cc`.

## 3. Les deux sources de downtime d'un BA

```mermaid
flowchart TD
  O["_own_downtime<br/>(un downtime posé sur ba_1 tourne)"] --> OR{"OU"}
  I["_inherited_downtime<br/>(BAM veut un downtime hérité)"] --> OR
  OR --> D["_in_downtime du BA"]
  D -- "change ?" --> E["nouvel événement de BA<br/>(reporting)"]
```

Les deux sources sont séparées : la fin du downtime hérité ne sort pas le BA de son propre downtime, et inversement (`ba::_update_in_downtime()`). Le BA n'ouvre un nouvel événement que si la combinaison change.

Le downtime hérité que BAM pose dans `Engine` revient vers `Broker` comme un downtime du service `ba_1`. `service_book` le reconnaît à son auteur (`Centreon Broker BAM Module`) et à son commentaire (`Automatic downtime triggered by BA downtime inheritance`) et le range à part (`bam_downtimes`) : il ne compte **pas** comme un downtime propre du BA. Sinon le BA compterait deux fois le même downtime et resterait en downtime jusqu'au retour de la suppression.

## 4. La règle d'héritage

Un BA en `inherit` recalcule son downtime hérité chaque fois qu'un de ses KPI change (`ba::_compute_inherited_downtime()`).

```mermaid
flowchart TD
  A["un KPI du BA change"] --> B{"BA en inherit ?"}
  B -- non --> Z["rien"]
  B -- oui --> C{"BA pas OK<br/>et chaque KPI pas OK<br/>est en downtime ?"}
  C -- "oui, pas encore de<br/>downtime hérité" --> D["downtime hérité = vrai"]
  C -- "non, un downtime<br/>hérité existe" --> F["downtime hérité = faux"]
  C -- "pas de changement" --> Z
  D --> G{"commandes suspendues ?<br/>(Engine central arrêté<br/>ou en démarrage)"}
  F --> G
  G -- non --> H["pb_inherited_downtime →<br/>SCHEDULE_SVC_DOWNTIME ou<br/>DEL_SVC_DOWNTIME_FULL"]
  G -- oui --> I["pas de commande :<br/>le rapprochement s'en chargera"]
```

Les commandes envoyées par `monitoring_stream` :

- `SCHEDULE_SVC_DOWNTIME;_Module_BAM_<poller>;ba_<id>;<maintenant>;4102444799;1;0;0;<auteur>;<commentaire>` : downtime fixe jusqu'en 2099 ;
- `DEL_SVC_DOWNTIME_FULL;_Module_BAM_<poller>;ba_<id>;;;1;0;;<auteur>;<commentaire>` : supprime les downtimes de ce service qui ont cet auteur et ce commentaire.

## 5. Comment `service_book` suit un downtime

Chaque `pb_downtime` reçu passe par `service_book::update()`. Le service n'est en downtime que tant que sa liste n'est pas vide : plusieurs downtimes qui se chevauchent sont donc gérés naturellement.

```mermaid
flowchart TD
  A["pb_downtime reçu"] --> B{"service écouté<br/>par un KPI ou un BA ?"}
  B -- non --> Z["ignoré"]
  B -- oui --> C{"auteur et commentaire<br/>de BAM ?"}
  C -- oui --> C1["rangé dans bam_downtimes<br/>(pour le rapprochement)"]
  C -- non --> D{"connu et<br/>sans fin ?"}
  D -- oui --> D1["ré-annonce : confirmé<br/>s'il était « à confirmer »"]
  D -- non --> E{"fin reçue d'un downtime connu<br/>et instance arrêtée ?"}
  E -- oui --> E1["« à confirmer » :<br/>le service reste en downtime"]
  E -- non --> F{"commencé, sans fin,<br/>mais fin prévue passée<br/>et instance pas en marche ?"}
  F -- oui --> F1["ignoré : déjà fini<br/>pendant l'arrêt"]
  F -- non --> G{"commencé<br/>sans fin ?"}
  G -- oui --> G1["ajouté à la liste ;<br/>si la liste était vide :<br/>downtime_update(true)"]
  G -- non --> H{"fin, annulation<br/>ou suppression ?"}
  H -- non --> H1["pas encore commencé : rien"]
  H -- oui --> I["retiré de la liste ;<br/>si la liste devient vide :<br/>downtime_update(false)"]
```

Pour chaque downtime, `service_book` garde son instance `Engine` et sa **fin prévue** : `end_time` pour un downtime fixe, `actual_start_time + duration` pour un downtime flexible.

### Downtimes qui se chevauchent (D1)

```mermaid
gantt
  title Un downtime long et un court sur le même service
  dateFormat HH:mm
  axisFormat %H:%M
  section Downtimes
  long (1 h)              :10:00, 60m
  court (10 min)          :10:10, 10m
  section Service en downtime
  liste non vide          :crit, 10:00, 60m
```

La fin du downtime court retire seulement son identifiant : la liste contient encore le long, le KPI et le BA restent en downtime. Avant le correctif, un BA ne gardait qu'un booléen pour ses downtimes propres, et la fin du court terminait tout.

## 6. Fonctionnement normal

### Un downtime posé sur les services d'un BA en `inherit`

```mermaid
sequenceDiagram
  participant U as Utilisateur
  participant E as Engine
  participant SB as service_book
  participant K as KPI
  participant BA as BA 1
  participant MS as monitoring_stream
  U->>E: downtime sur le service A
  E->>SB: pb_downtime (started)
  SB->>K: downtime_update(true)
  K->>BA: notify_parents_of_change()
  BA->>BA: tous les KPI en erreur en downtime : hérité = vrai
  BA->>MS: pb_inherited_downtime(in_downtime=true)
  MS->>E: SCHEDULE_SVC_DOWNTIME sur ba_1
  E->>SB: pb_downtime sur ba_1, auteur BAM
  SB->>SB: rangé dans bam_downtimes,<br/>pas dans la liste des downtimes de ba_1
  Note over SB,BA: le downtime hérité ne devient pas<br/>un downtime propre du BA
  Note over E,SB: plus tard, fin du downtime sur le service A
  E->>SB: pb_downtime (actual_end_time)
  SB->>K: downtime_update(false)
  K->>BA: notify_parents_of_change()
  BA->>MS: pb_inherited_downtime(in_downtime=false)
  MS->>E: DEL_SVC_DOWNTIME_FULL sur ba_1
  E->>SB: pb_downtime ba_1 supprimé
  SB->>SB: retiré de bam_downtimes
```

### Downtime hérité et downtime propre ensemble (D2)

```mermaid
gantt
  title BA 1 : deux sources indépendantes
  dateFormat HH:mm
  axisFormat %H:%M
  section Sources
  downtime hérité (service en downtime)  :10:00, 30m
  downtime posé sur le BA                :10:10, 60m
  section BA en downtime
  hérité OU propre                       :crit, 10:00, 70m
```

Le service redevient OK à 10:30 : BAM supprime **seulement** son downtime hérité (le `DEL_SVC_DOWNTIME_FULL` filtre par auteur et commentaire), le BA reste en downtime grâce au downtime posé par l'utilisateur.

## 7. L'état des instances `Engine`

Quand `Engine` s'arrête, `cbmod` envoie `pb_instance(running=false)`, puis supprime **chacun** de ses downtimes : ces suppressions ont la forme d'une vraie fin (`actual_end_time` et `deletion_time` renseignés). Quand il démarre, il envoie `pb_instance(running=true)`, ré-annonce ses downtimes encore valables (lus dans `retention.dat`), puis `pb_instance_configuration(loaded=true)`. Un rechargement d'`Engine` n'envoie que `loaded=true`.

`service_book` suit donc chaque instance avec trois états. « En démarrage » est un état transitoire : `Engine` tourne déjà et ré-annonce ses downtimes, mais BAM n'est en phase avec lui qu'après le `loaded=true`. Jusque-là, l'absence d'un downtime ne prouve rien.

**Le cycle normal**, depuis un `Engine` arrêté :

```mermaid
stateDiagram-v2
  state "arrêtée" as arretee
  state "en démarrage" as en_demarrage
  state "en marche" as en_marche
  [*] --> arretee
  arretee --> en_demarrage: running=true
  en_demarrage --> en_marche: loaded=true
  en_marche --> arretee: running=false
```

L'événement `running=true` ne mène pas à « en marche » : pour BAM, l'instance n'est en marche qu'au `loaded=true`.

**Ce qui arrive aux downtimes** pendant ce cycle :

```mermaid
sequenceDiagram
  participant E as Engine
  participant SB as service_book
  Note over SB: en marche<br/>aucun downtime à confirmer
  E->>SB: running=false
  Note over SB: arrêtée
  E->>SB: suppression de dt 1 et dt 2
  Note over SB: dt 1 et dt 2 à confirmer,<br/>le service reste en downtime
  E->>SB: running=true
  Note over SB: en démarrage
  E->>SB: ré-annonce de dt 1
  Note over SB: dt 1 confirmé,<br/>dt 2 toujours à confirmer
  E->>SB: loaded=true
  Note over SB: dt 2 se termine,<br/>rapprochement des downtimes hérités (central)
  Note over SB: en marche<br/>aucun downtime à confirmer
```

**Les cas particuliers**, en dehors du cycle normal :

```mermaid
stateDiagram-v2
  state "en marche" as en_marche
  state "arrêtée" as arretee
  state "en démarrage" as en_demarrage
  en_marche --> en_demarrage: crash puis redémarrage,<br/>running=true sans running=false
  en_demarrage --> arretee: arrêt pendant le démarrage,<br/>running=false
  en_marche --> en_marche: rechargement d'Engine,<br/>loaded=true seul
```

- **Crash** : aucun `running=false` ni suppression n'est reçu. Au `running=true`, tous les downtimes connus de l'instance passent « à confirmer ».
- **Arrêt pendant le démarrage** : les downtimes « à confirmer » le restent, jusqu'au prochain démarrage.
- **Rechargement** : rien ne change, aucun downtime ne se termine.
- **Instance inconnue** (`cbd` démarré sans cache, ou instance absente du cache) : elle est « en marche ».

Le détail, état par état :

| Instance | Événement reçu | Effet |
|---|---|---|
| en marche | `running=false` | l'instance passe « arrêtée » |
| arrêtée | fin ou suppression d'un downtime connu de cette instance | le downtime passe « à confirmer » ; le KPI ou le BA reste en downtime |
| arrêtée ou en marche | `running=true` | l'instance passe « en démarrage » ; **tous** ses downtimes connus passent « à confirmer » |
| en démarrage | ré-annonce d'un downtime « à confirmer » | il est confirmé et continue |
| en démarrage | `loaded=true` | les downtimes non confirmés se terminent ; rapprochement des downtimes hérités si c'est l'instance centrale ; l'instance repasse « en marche » |
| en démarrage | `running=false` | l'instance repasse « arrêtée », les « à confirmer » le restent |
| en démarrage | fin ou suppression d'un downtime | vraie fin : le downtime se termine |
| en marche | `loaded=true` seul | rechargement d'`Engine` : rien |

Un downtime « à confirmer » est un downtime que l'arrêt d'`Engine` a supprimé, mais qui aurait continué sans cet arrêt. Il attend que le nouvel `Engine` le ré-annonce (il continue) ou non (il se termine).

**Une instance « en marche » n'a jamais de downtime « à confirmer »** :
- en entrant dans l'état, au `loaded=true`, tous les downtimes qui restaient « à confirmer » se terminent ;
- pendant tout l'état, une suppression de downtime est une vraie fin, puisque `Engine` tourne : le downtime sort de la liste.

Des downtimes « à confirmer » n'existent donc que pour une instance arrêtée (tous ceux supprimés par l'arrêt) ou en démarrage (ceux qu'elle n'a pas encore ré-annoncés).

**Date de fin d'un downtime non confirmé** : `min(fin prévue, start_time du nouvel Engine)`, sans jamais fermer l'événement en cours avant son ouverture. On prend le `start_time` de l'instance plutôt que la date de réception, car `cbd` peut recevoir ces événements bien plus tard.

**Commandes de downtime hérité suspendues** : tant que l'instance **centrale** (celle qui porte `_Module_BAM_<poller>`) est arrêtée ou en démarrage, aucun BA n'envoie de `SCHEDULE_SVC_DOWNTIME` ni de `DEL_SVC_DOWNTIME_FULL`. Une commande envoyée pendant la fenêtre pourrait revenir après `loaded=true` et doubler le downtime. Le rapprochement fait le travail à la fin de la fenêtre.

## 8. `Engine` s'arrête puis redémarre (D4)

```mermaid
sequenceDiagram
  participant E as Engine
  participant SB as service_book
  participant K as KPI
  participant BA as BA 1
  Note over SB: service A : downtimes 1 (long) et 2 (court)
  E->>SB: pb_instance(running=false)
  SB->>BA: commandes suspendues (instance centrale)
  E->>SB: pb_downtime 1 supprimé
  SB->>SB: 1 « à confirmer »
  E->>SB: pb_downtime 2 supprimé
  SB->>SB: 2 « à confirmer »
  Note over K,BA: KPI et BA restent en downtime, aucun événement
  Note over E: Engine arrêté
  E->>SB: pb_instance(running=true, start_time=T)
  SB->>SB: tous les downtimes de l'instance « à confirmer »
  E->>SB: pb_downtime 1 (ré-annonce)
  SB->>SB: 1 confirmé
  E->>SB: pb_instance_configuration(loaded=true)
  SB->>SB: 2 non confirmé : fin à min(fin prévue, T)
  Note over K: la liste contient encore 1 : toujours en downtime
  SB->>BA: reprise des commandes, rapprochement (§ 11)
```

Avant le correctif, BAM terminait les downtimes à leur suppression par l'arrêt : le BA sortait du downtime à chaque redémarrage d'`Engine`, c'est-à-dire à chaque déploiement de configuration.

### Un downtime finit pendant l'arrêt d'`Engine`

```mermaid
gantt
  title Le downtime 2 finit pendant l'arrêt
  dateFormat HH:mm
  axisFormat %H:%M
  section Engine
  en marche            :10:00, 15m
  arrêté               :crit, 10:15, 10m
  en marche            :10:25, 20m
  section Downtimes
  1 (long)             :10:00, 45m
  2 (fin prévue 10h20) :10:05, 15m
```

`Engine` ne ré-annonce pas le downtime 2 au redémarrage, qui est déjà fini : à `loaded=true`, BAM le termine à `min(10:20, 10:25) = 10:20`. Le downtime 1 est ré-annoncé et continue.

Pour un **downtime flexible**, la fin prévue est `actual_start_time + duration`, pas la fin de sa fenêtre. `Engine` relance un downtime flexible à son redémarrage ; ce cas est couvert par les tests unitaires `BamDowntimeInstances.*FlexibleDowntime*`.

### Crash d'`Engine`

```mermaid
sequenceDiagram
  participant E as Engine
  participant SB as service_book
  Note over SB: downtimes 1 et 2 en cours
  Note over E: kill -9 : ni running=false ni suppressions
  E->>SB: pb_instance(running=true)
  SB->>SB: 1 et 2 « à confirmer »
  E->>SB: pb_downtime 1 (lu dans retention.dat)
  SB->>SB: 1 confirmé
  E->>SB: loaded=true
  SB->>SB: 2 se termine
```

`running=true` met tous les downtimes de l'instance « à confirmer » : c'est ce qui rattrape le crash, où aucune suppression n'est arrivée. `Engine` ne garde que la rétention de sa dernière sauvegarde.

### Rechargement d'`Engine`

```mermaid
sequenceDiagram
  participant E as Engine
  participant SB as service_book
  E->>SB: pb_instance_configuration(loaded=true)
  SB->>SB: instance en marche : rien
```

Pas de ré-annonce, donc pas de rapprochement : sinon BAM reposerait un downtime hérité qu'`Engine` a déjà (doublon).

### `Engine` qui ne revient pas, poller disparu

Sans minuteur ni thread, `monitoring_stream::write()` et `flush()` appellent `service_book::expire_downtimes()` au plus une fois par minute :

```mermaid
flowchart TD
  A["write() ou flush()"] --> B{"dernier contrôle<br/>il y a plus d'une minute ?"}
  B -- non --> Z["rien"]
  B -- oui --> C["pour chaque downtime dont la fin prévue est passée<br/>(index _by_end, trié par fin prévue)"]
  C --> D{"« à confirmer »<br/>et fin prévue passée ?"}
  D -- oui --> F["fin à sa fin prévue"]
  D -- non --> E{"fin prévue dépassée<br/>de plus de 10 min ?"}
  E -- oui --> F
  E -- non --> Z
```

Le premier cas couvre un `Engine` arrêté qui ne redémarre pas. Le second couvre un poller retiré sans `running=false` (coupure réseau, machine supprimée) : aucun downtime ne reste bloqué, alors que la fin d'un `Engine` vivant arrive en moins d'une seconde.

Les downtimes qui ont une fin prévue sont aussi rangés par cette fin dans un index de `service_book` (`_by_end`, un `absl::btree_set`). Le contrôle parcourt l'index depuis la fin la plus ancienne et s'arrête à la première qui n'est pas passée : son coût ne dépend pas du nombre de services suivis. Chaque ajout ou retrait d'un downtime met l'index à jour (`_add_downtime()`, `_erase_downtime()`, `purge()`), en O(log n), sans le parcourir.

### Ré-annonce d'un downtime déjà fini

Pendant l'arrêt d'`Engine`, BAM peut avoir terminé un downtime à sa fin prévue (contrôle ci-dessus). Si `Engine` le relit dans sa rétention et le ré-annonce, `service_book` voit que sa fin prévue est passée et l'ignore : le KPI ne repasse pas en downtime.

### Plusieurs pollers

Chaque downtime garde son instance. Le redémarrage d'un poller ne touche que les downtimes de ses services ; ceux d'un autre poller, sur les KPI du même BA, ne bougent pas. Seule l'instance centrale suspend les commandes de downtime hérité et déclenche le rapprochement.

## 9. `Broker` redémarre (D3)

À son arrêt, BAM écrit son cache (`~monitoring_stream()` → `_write_cache()`) : états des services, downtimes hérités des BA, **état des instances qui ne sont pas en marche** (`InstanceState` dans `ServicesBookState`, `bbdo/bam_state.proto`) et, pour chacune, **ses downtimes à confirmer** (`PendingDowntime`). Les downtimes en cours ne sont pas dans le cache : au démarrage, ils sont relus dans la table `downtimes` de la base storage, que `unified_sql` tient à jour en continu.

```mermaid
sequenceDiagram
  participant DB as base storage
  participant C as cache BAM
  participant MS as monitoring_stream
  participant SB as service_book
  Note over MS: démarrage de cbd (constructeur)
  MS->>MS: update() : configuration lue en base, KPI et BA créés
  MS->>C: _read_cache()
  C-->>SB: états des services, instances arrêtées ou en démarrage,<br/>leurs downtimes à confirmer
  C-->>MS: downtimes hérités des BA
  MS->>DB: SELECT ... FROM downtimes WHERE started=1 AND cancelled=0<br/>AND actual_end_time IS NULL AND deletion_time IS NULL
  DB-->>MS: downtimes en cours
  MS->>SB: update(pb_downtime) sans visitor, aucun événement écrit
  Note over SB: ré-annonce ultérieure par Engine = downtime connu, ignorée
```

- **Arrêt propre de `cbd`** : la table est à jour ; le KPI ou le BA est déjà en downtime d'après son dernier événement.
- **`cbd` tué (`kill -9`)** : le cache n'est pas écrit, les instances repartent « en marche ». La table reste juste : un downtime supprimé pendant l'arrêt de `cbd` n'y est plus en cours, il ne laisse pas d'identifiant fantôme.
- **Retard de la base** : des événements encore en file arrivent ensuite, dans l'ordre, et la rattrapent.
- **`cbd` redémarré entre `running=true` et `loaded=true`** : il retrouve l'instance « en démarrage » dans son cache, avec les downtimes qu'elle n'a pas encore ré-annoncés.
- **`cbd` redémarré pendant l'arrêt d'`Engine`** : voir ci-dessous.

```mermaid
flowchart LR
  subgraph arret["arrêt de cbd"]
    A1["service_book"] -- "instances arrêtées /<br/>en démarrage,<br/>downtimes à confirmer" --> CA["cache BAM"]
  end
  subgraph demarrage["démarrage de cbd"]
    CA2["cache BAM"] -- "instances, downtimes à confirmer,<br/>états des services, downtimes hérités" --> B1["service_book / BA"]
    DB["table downtimes"] -- "downtimes en cours" --> B1
  end
  CA -.-> CA2
```

### Contenu du cache BAM

Pendant que `cbd` tourne, l'état vivant est dans `service_book` :
- `_instances` donne, pour chaque instance `Engine`, son état et sa date de démarrage ;
- la liste des downtimes de chaque service donne, pour chaque downtime, son instance, sa fin prévue et s'il est « à confirmer » (`pending`).

Le cache n'en est qu'une image, écrite à l'arrêt de `cbd` et relue à son démarrage. Il contient un `ServicesBookState` (`bbdo/bam_state.proto`) et un `InheritedDowntime` (`bbdo/bam.proto`) par BA qui a un downtime hérité.

```mermaid
classDiagram
  class ServicesBookState {
    service : ServiceState[*]
    instance : InstanceState[*]
  }
  class ServiceState {
    host_id, service_id
    current_state, last_hard_state
    last_check, state_type, acknowledged
  }
  class InstanceState {
    instance_id
    state : 1 arrêtée, 2 en démarrage
    start_time
    downtime : PendingDowntime[*]
  }
  class PendingDowntime {
    host_id, service_id
    id
    expected_end
  }
  class InheritedDowntime {
    ba_id
    in_downtime
  }
  ServicesBookState *-- ServiceState
  ServicesBookState *-- InstanceState
  InstanceState *-- PendingDowntime
```

Un `InstanceState` n'est écrit que pour une instance qui n'est pas en marche. Ce qu'il contient dépend de l'état de l'instance à l'arrêt de `cbd` :

| État de l'instance | `InstanceState` | `PendingDowntime` |
|---|---|---|
| en marche | aucun | aucun |
| arrêtée | oui, `state = 1` | tous ses downtimes supprimés par l'arrêt |
| en démarrage | oui, `state = 2` | ceux qu'elle n'a pas encore ré-annoncés |

- **Un `PendingDowntime` par downtime.** Deux downtimes « à confirmer » sur le même service donnent deux `PendingDowntime`, avec le même `host_id`/`service_id` et des `id` différents. Ils sont dans le même `InstanceState`, puisqu'un service n'est surveillé que par un poller.
- **Une instance absente du cache est « en marche ».** C'est aussi le cas après un `kill -9` de `cbd` ou au premier démarrage, sans cache.
- **Les downtimes en cours ne sont pas dans le cache** : l'amorce les relit dans la table `downtimes`.

Exemple : le downtime d'un mois et le downtime récurrent du ticket, sur le service 314 de l'hôte 16, au moment où `cbd` s'arrête pendant l'arrêt d'`Engine` :

```
InstanceState {
  instance_id: 1
  state: 1            # arrêtée
  start_time: …
  downtime { host_id: 16  service_id: 314  id: 7   expected_end: <dans un mois> }
  downtime { host_id: 16  service_id: 314  id: 12  expected_end: <ce soir 22h> }
}
```

Au retour d'`Engine`, le downtime 7 est ré-annoncé et confirmé ; le downtime 12, fini pendant l'arrêt, n'est pas ré-annoncé et se termine au `loaded=true`, daté de 22h. Le service reste en downtime grâce au downtime 7.

### `cbd` redémarré pendant l'arrêt d'`Engine`

À l'arrêt d'`Engine`, `unified_sql` marque tous ses downtimes annulés et finis dans la table (`_clean_tables()`). L'amorce ne peut donc pas retrouver les downtimes « à confirmer » : seul le cache les connaît.

```mermaid
sequenceDiagram
  participant E as Engine
  participant SB as service_book
  participant C as cache BAM
  participant DB as table downtimes
  participant K as KPI
  E->>SB: instance running=false
  E->>SB: DOWNTIME_DELETE (dt 2, fin prévue 10h20)
  Note over SB: dt 2 à confirmer, KPI toujours en downtime
  E->>DB: (unified_sql) dt 2 annulé, actual_end_time renseigné
  Note over SB,C: arrêt de cbd
  SB->>C: InstanceState(arrêtée, downtime = [dt 2, fin 10h20])
  Note over SB,C: démarrage de cbd
  C->>SB: instance arrêtée, dt 2 à confirmer
  DB-->>SB: amorce : dt 2 n'est plus en cours, rien
  Note over K: en downtime d'après son dernier événement
  Note over E: 10h20 : dt 2 finit pendant l'arrêt
  E->>SB: instance running=true
  Note over E: dt 2 fini, pas ré-annoncé
  E->>SB: instance_configuration loaded=true
  SB->>K: downtime_update(false, 10h20)
  Note over K: sort du downtime, daté de la fin prévue
```

Sans ces downtimes dans le cache, la liste serait vide au `loaded` : le KPI, en downtime d'après son dernier événement, y resterait jusqu'au prochain downtime de son service, et le BA garderait son downtime hérité.

## 10. `Broker` se recharge (D5, D8)

Un rechargement de `cbd` (SIGHUP, et à chaque redémarrage d'`Engine` depuis l'interface Centreon) garde les flux BAM et relit la configuration BAM en base :

```mermaid
sequenceDiagram
  participant EP as applier d'endpoints
  participant F as failover BAM
  participant MS as monitoring_stream
  participant AP as applier BAM
  participant RS as reporting_stream
  EP->>EP: configuration de l'endpoint inchangée : endpoint gardé
  EP->>F: update()
  F->>MS: update() (dans le thread du failover)
  MS->>AP: apply(configuration lue en base)
  AP->>AP: KPI et BA inchangés gardés avec leur état
  AP->>AP: KPI modifiés recréés, liste des downtimes gardée dans service_book
  AP->>AP: purge des services sans écouteur
  MS->>RS: dimensions (BA, BV, KPI, timeperiods)
```

- **D8** : la factory BAM ajoutait aux endpoints un paramètre `timestamp` qui changeait à chaque lecture : les flux BAM étaient détruits et recréés à chaque rechargement, avec tout leur état. Ce paramètre est supprimé.
- **D5** : `configuration::kpi::operator==` et `configuration::ba::operator==` ne comparent que la configuration ; l'état relu en base n'initialise qu'un KPI créé. `kpi_service::set_initial_event()` ne fait plus rien pour un KPI qui a déjà un événement.
- La liste des downtimes est dans `service_book`, par service : elle survit à la recréation d'un KPI (vrai changement de configuration). Les entrées sans écouteur ne sont effacées qu'à la fin de `applier::state::apply()`.
- Le cache n'est lu qu'au démarrage, jamais au rechargement : il ne remplace pas l'état vivant par celui du dernier arrêt.

### Déploiement de configuration : `Engine` redémarre puis `Broker` se recharge

C'est le cas de production du ticket : chaque déploiement de configuration fait les deux.

```mermaid
sequenceDiagram
  participant E as Engine
  participant B as cbd (BAM)
  participant K as KPI / BA
  E->>B: running=false, suppressions
  B->>B: downtimes « à confirmer »
  E->>B: running=true, ré-annonces, loaded=true
  B->>B: confirmés / terminés, rapprochement
  Note over B: SIGHUP de cbd
  B->>B: flux gardés, configuration relue,<br/>KPI et service_book gardés
  Note over K: toujours en downtime tant qu'un downtime tourne
```

L'ordre inverse (rechargement de `Broker` puis redémarrage d'`Engine`) se passe de la même façon : chaque étape garde l'état de la précédente.

## 11. Downtime posé sur un BA et rapprochement avec `Engine` (D6)

`Engine` écrit et relit dans `retention.dat` tous ses downtimes, y compris ceux des services `ba_*`. Avant le correctif, il filtrait ceux de `_Module_BAM_*`, pour éviter que BAM repose son downtime hérité par-dessus celui relu en rétention ; mais il perdait aussi les downtimes posés par un utilisateur sur un BA.

Désormais, au `loaded=true` qui termine le démarrage de l'instance centrale, chaque BA compare le downtime hérité qu'il veut avec les downtimes BAM qu'`Engine` a ré-annoncés sur `ba_<id>` :

```mermaid
flowchart TD
  A["loaded=true de l'instance centrale<br/>à la fin de son démarrage"] --> B["reprise des commandes"]
  B --> C["pour chaque BA : n = downtimes BAM<br/>ré-annoncés sur ba_id"]
  C --> D{"BA encore en inherit ?"}
  D -- non --> D1["downtime hérité voulu = non"]
  D -- oui --> D2["voulu = son calcul"]
  D1 & D2 --> E{"voulu ?"}
  E -- oui --> F{"n ?"}
  F -- "n = 1" --> F1["rien : confirmé"]
  F -- "n = 0" --> F2["SCHEDULE_SVC_DOWNTIME"]
  F -- "n > 1" --> F3["DEL_SVC_DOWNTIME_FULL<br/>puis SCHEDULE_SVC_DOWNTIME"]
  E -- non --> G{"n ?"}
  G -- "n = 0" --> G1["rien"]
  G -- "n ≥ 1" --> G2["DEL_SVC_DOWNTIME_FULL"]
```

| BAM veut un downtime hérité | `Engine` en a ré-annoncé | Action | Quand ça arrive |
|---|---|---|---|
| oui | un | rien | cas normal |
| oui | aucun | `SCHEDULE_SVC_DOWNTIME` | `Engine` plus ancien qui filtre encore, rétention perdue |
| oui | plusieurs | suppression de tous, puis un nouveau | héritage de l'ancien comportement |
| non | au moins un | `DEL_SVC_DOWNTIME_FULL` | la suppression a été demandée pendant l'arrêt d'`Engine` et perdue, ou le BA a cessé d'hériter |
| non | aucun | rien | — |

Un downtime posé par un utilisateur sur le BA n'est pas concerné : il n'a pas l'auteur et le commentaire de BAM, il est ré-annoncé et confirmé comme celui d'un service.

```mermaid
sequenceDiagram
  participant U as Utilisateur
  participant E as Engine
  participant SB as service_book
  participant BA as BA 1
  U->>E: downtime d'un mois sur ba_1
  E->>SB: pb_downtime sur ba_1
  SB->>BA: downtime_update(true) : downtime propre
  Note over E: redémarrage d'Engine
  E->>SB: running=false, suppression du downtime
  SB->>SB: « à confirmer »
  E->>SB: running=true, ré-annonce (lu dans retention.dat)
  SB->>SB: confirmé
  E->>SB: loaded=true
  Note over BA: toujours en downtime
```

### Le BA cesse d'hériter pendant l'arrêt d'`Engine`

La politique du BA passe de `inherit` à autre chose pendant qu'`Engine` est arrêté, puis `cbd` redémarre. `Engine` relit le downtime hérité dans sa rétention et le ré-annonce : au `loaded=true`, le BA n'en veut plus et BAM envoie `DEL_SVC_DOWNTIME_FULL`.

## 12. Le reporting (D7)

Un événement de BA est daté par `_last_kpi_update`, la date du dernier changement d'un KPI. `reporting_stream` retrouve un événement par `(ba_id, start_time)` : un nouvel événement de même clé fait un `UPDATE` de la ligne existante. Avant le correctif, un début ou une fin de downtime posé sur le BA ne déplaçait pas cette date : l'événement en downtime était fermé avec `end_time == start_time`, puis réécrit hors downtime.

```mermaid
sequenceDiagram
  participant BA as BA 1
  participant RS as reporting_stream
  Note over BA: dernier changement de KPI à 10:00
  BA->>RS: événement (start 10:00, en downtime)
  Note over BA: fin d'un downtime du BA à 10:30
  BA->>BA: _last_kpi_update = max(10:00, 10:30)
  BA->>RS: fin de l'événement à 10:30
  BA->>RS: nouvel événement (start 10:30, hors downtime)
  Note over RS: deux lignes distinctes,<br/>la ligne en downtime est conservée
```

`kpi_service::downtime_update()` borne de la même façon une date reçue après coup (downtime terminé à sa fin prévue pendant l'arrêt d'`Engine`) au début de l'événement en cours.

## 13. BBDO 2

Les événements BBDO 2 (`neb::downtime`, `neb::instance`, `neb::instance_configuration`) sont convertis en protobuf par `bbdo2_to_bbdo3()` à l'entrée de `monitoring_stream::write()`. `service_book` n'a qu'un chemin par type d'événement ; tous les cas ci-dessus s'appliquent en BBDO 2 (tests `BEBAMDTOVLB*`).

## 14. Limites connues

- **Auteur et commentaire de BAM** : un utilisateur qui poserait un downtime avec exactement le même auteur et le même commentaire serait pris pour BAM.
- **Décalage de versions** : un `Engine` récent (sans filtre) avec un `cbd` central plus ancien (qui repose son downtime hérité) ajoute un downtime hérité à chaque redémarrage. La mise à jour commence habituellement par le central ; à signaler dans les notes de version.
- **Événements de KPI** : la collision `(start_time)` de D7 existe aussi pour les événements de KPI (un début de downtime et un changement d'état dans la même seconde). Hors périmètre.
- **`cbd` tué (`kill -9`) pendant l'arrêt d'`Engine`** : le cache n'est pas écrit, les downtimes à confirmer sont perdus. Un downtime fini pendant l'arrêt laisse le KPI en downtime jusqu'au prochain downtime de son service.
- **Anciens pollers** : une instance qui n'enverrait jamais `loaded=true` reste « en démarrage » ; seule la marge de 10 min débloque ses downtimes.

## 15. Tests

| Cas | Robot (BBDO 3) | Robot (BBDO 2) | Unitaires |
|---|---|---|---|
| Downtimes qui se chevauchent sur le BA (D1) | `BEBAMDTOVL1` | | `BaOverlappingOwnDowntimes`, `BaOverlappingOwnDowntimesPb` |
| Downtimes qui se chevauchent sur les services, règle d'héritage | `BEBAMDTOVL2` | `BEBAMDTOVLB2` | `BamBA.KpiServiceDt*` |
| `Broker` redémarre (D3) | `BEBAMDTOVL3`, `BEBAMDTOVL5` | | |
| Hérité et propre (D2) | `BEBAMDTOVL4` | | `BaInheritedDowntimeOutlivesOwnOne`, `BaOwnDowntimeOutlivesInheritedOne` |
| Datation des événements de BA (D7) | contrôlée par tous les `BEBAMDTOVL*` | | `BaDowntimeEventsAreDatedByTheDowntime` |
| `Engine` redémarre puis `Broker` se recharge (D4, D5, D8) | `BEBAMDTOVL6` | `BEBAMDTOVLB6` | `EngineStopKeepsDowntimes`, `BamDowntimesReload.ReloadKeepsKpiDowntimes` |
| `Broker` se recharge puis `Engine` redémarre | `BEBAMDTOVL7` | | |
| Downtime fini pendant l'arrêt d'`Engine` | `BEBAMDTOVL8` | | `UnannouncedDowntimeEndsAtLoaded` |
| Downtime utilisateur sur le BA (D6) | `BEBAMDTOVL9` | `BEBAMDTOVLB9` | `engine/tests/bam_virtual_host.cc` |
| Le BA cesse d'hériter pendant l'arrêt | `BEBAMDTOVL10` | | `UnwantedInheritedDowntimeAnnouncedIsRemoved` |
| Rechargement d'`Engine` | `BEBAMDTOVL11` | | `EngineReloadChangesNothing` |
| Crash d'`Engine` | `BEBAMDTOVL12` | | `EngineCrashUnannouncedDowntimeEnds` |
| `cbd` tué, downtime supprimé pendant l'arrêt | `BEBAMDTOVL14` | | |
| `cbd` redémarré pendant l'arrêt d'`Engine` | `BEBAMDTOVL16` | | `BrokerRestartKeepsDowntimesWaitingForEngine`, `BrokerRestartDowntimeAnnouncedAgainIsKept` |
| Plusieurs pollers | | | `OtherInstanceRestartIgnored` |
| `Engine` qui ne revient pas, poller disparu | | | `PendingDowntimeEndsAtItsEndWithoutRestart`, `RunningDowntimeEndsAfterTheMargin` |
| Downtime flexible | | | `PendingFlexibleDowntimeEndsAfterItsDuration`, `UnannouncedFlexibleDowntimeEndsAfterItsDuration` |
| Ré-annonce d'un downtime déjà fini | | | `FinishedDowntimeAnnouncedAgainIgnored` |
| Rapprochement du downtime hérité | | | `InheritedDowntimeAnnouncedAgainIsKept`, `InheritedDowntimeNotAnnouncedIsSetAgain` |
| Pas de commande pendant la fenêtre | | | `NoInheritedCommandDuringTheWindow` |
| Rechargement de `Broker` garde les flux BAM | `BAM_RELOAD_ON_CBD_RELOAD` | | |
| Conversion BBDO 2 | | | `bbdo2_to_bbdo3_test.cc` |

Les tests Robot sont dans `tests/bam/pb_inherited_downtime.robot`, `tests/bam/inherited_downtime.robot` et `tests/bam/bam_pb.robot` ; les tests unitaires dans `broker/bam/test/ba/downtimes.cc` et `downtimes_instances.cc`.
