# Macros d'Engine

<!-- TOC -->
* [Macros d'Engine](#macros-dengine)
  * [Utiliser les macros](#utiliser-les-macros)
    * [Qu'est-ce qu'une macro ?](#quest-ce-quune-macro-)
    * [Les sortes de macros](#les-sortes-de-macros)
    * [Où les macros sont-elles remplacées ?](#où-les-macros-sont-elles-remplacées-)
    * [Viser un autre objet ou un groupe](#viser-un-autre-objet-ou-un-groupe)
    * [Des macros dans les macros](#des-macros-dans-les-macros)
    * [Caractères particuliers](#caractères-particuliers)
    * [Valeurs chiffrées](#valeurs-chiffrées)
    * [Macros dans l'environnement de la commande](#macros-dans-lenvironnement-de-la-commande)
    * [Identifiants d'événement et de problème](#identifiants-dévénement-et-de-problème)
  * [Catalogue des macros](#catalogue-des-macros)
    * [Hôte](#hôte)
    * [Groupe d'hôtes](#groupe-dhôtes)
    * [Service](#service)
    * [Groupe de services](#groupe-de-services)
    * [Contact](#contact)
    * [Groupe de contacts](#groupe-de-contacts)
    * [Notification](#notification)
    * [Date et heure](#date-et-heure)
    * [Totaux](#totaux)
    * [Valeurs du poller](#valeurs-du-poller)
  * [Fonctionnement interne](#fonctionnement-interne)
  * [1. Le contexte `macro_context`](#1-le-contexte-macro_context)
  * [2. Préparation du contexte par l'appelant](#2-préparation-du-contexte-par-lappelant)
  * [3. Évaluation d'une macro](#3-évaluation-dune-macro)
    * [Syntaxe, cas par cas](#syntaxe-cas-par-cas)
  * [4. Valeurs, caches et recalculs](#4-valeurs-caches-et-recalculs)
    * [Le périmètre d'un contact pour les `$TOTAL*$`](#le-périmètre-dun-contact-pour-les-total)
    * [Problèmes « non traités »](#problèmes--non-traités-)
  * [5. Organisation du code](#5-organisation-du-code)
  * [6. Tests](#6-tests)
  * [7. Mesures](#7-mesures)
    * [7.1 Macros standard, par famille](#71-macros-standard-par-famille)
    * [7.2 Autres formes, macros coûteuses et parcours complets](#72-autres-formes-macros-coûteuses-et-parcours-complets)
    * [7.3 Lecture](#73-lecture)
  * [8. Évolution envisagée : contraindre les noms de macros](#8-évolution-envisagée--contraindre-les-noms-de-macros)
    * [La situation actuelle](#la-situation-actuelle)
    * [La proposition](#la-proposition)
    * [Ce que cela apporterait](#ce-que-cela-apporterait)
    * [Ce que cela n'apporterait pas](#ce-que-cela-napporterait-pas)
    * [Avant de décider](#avant-de-décider)
<!-- TOC -->

Ce document décrit comment `Engine` remplace les macros (`$HOSTNAME$`, `$SERVICESTATE$`, `$CONTACTEMAIL$`, `$ARG1$`, `$_HOSTFOO$`…) dans les lignes de commande des checks, des notifications et des event handlers. Les deux premières parties s'adressent aux utilisateurs : ce qu'on peut écrire, et la liste des macros. La troisième décrit l'implémentation, dans `engine/macros/`.

## Utiliser les macros

### Qu'est-ce qu'une macro ?

Une macro est un nom entre deux `$`, comme `$HOSTADDRESS$`, écrit dans une commande. Juste avant de lancer la commande, `Engine` remplace chaque macro par sa valeur. Avec la commande `check_ping` définie par :

```
command_line  $USER1$/check_icmp -H $HOSTADDRESS$ -w $ARG1$ -c $ARG2$
```

et un hôte d'adresse `10.0.0.1` qui l'appelle sous la forme `check_ping!200,20%!500,60%`, `Engine` lance :

```
/usr/lib64/nagios/plugins/check_icmp -H 10.0.0.1 -w 200,20% -c 500,60%
```

Les noms de macros sont sensibles à la casse : `$hostaddress$` n'est pas `$HOSTADDRESS$`.

### Les sortes de macros

| Sorte | Exemples | D'où vient la valeur |
|---|---|---|
| macros standard | `$HOSTADDRESS$`, `$SERVICESTATE$`, `$CONTACTEMAIL$`, `$DATE$` | calculée par `Engine` : configuration et état courant des objets (voir le [catalogue](#catalogue-des-macros)) |
| macros de ressources | `$USER1$`, `$CENTREONPLUGINS$` | le fichier de ressources (`resource_file`), une ligne `$NOM$=valeur` par macro |
| macros personnalisées | `$_HOSTSNMPCOMMUNITY$`, `$_SERVICECRITICAL$`, `$_CONTACTPHONE$` | une variable `_NOM` déclarée sur l'hôte, le service ou le contact |
| arguments | `$ARG1$` … `$ARG32$` | les arguments de la commande, après les `!` |

**Macros de ressources.** Elles servent aux chemins (`$USER1$=/usr/lib64/nagios/plugins`) et aux secrets (mots de passe, communautés SNMP), qu'on ne veut pas voir dans la configuration des objets. Leur nom est libre : `$USER1$` comme `$CENTREONPLUGINS$`. Une macro `$USERn$` non définie vaut une chaîne vide ; une autre macro non définie est une macro inconnue (voir [Caractères particuliers](#caractères-particuliers)). Le fichier est relu à chaque rechargement d'`Engine`.

**Macros personnalisées.** Une variable `_SNMPCOMMUNITY` déclarée sur un hôte donne la macro `$_HOSTSNMPCOMMUNITY$` : le préfixe `_HOST`, `_SERVICE` ou `_CONTACT` dit sur quel objet chercher, et la suite est le nom de la variable, sans son `_`. Elles s'héritent des modèles comme les autres attributs. Le nom de la variable est sensible à la casse. Si l'objet n'a pas la variable, la macro est inconnue.

**Arguments.** La commande d'un hôte ou d'un service s'écrit `nom!arg1!arg2…` : `$ARG1$` vaut `arg1`, `$ARG2$` vaut `arg2`, etc., 32 arguments au plus. Un `\` devant un `!` le garde dans l'argument. Un argument absent vaut une chaîne vide. Les commandes de notification d'un contact n'ont pas d'arguments : leurs `$ARGn$` sont vides.

### Où les macros sont-elles remplacées ?

Les macros sont remplacées dans les lignes de commande des checks d'hôtes et de services, des notifications, des event handlers et des commandes OCSP/OCHP. Chaque commande a son **contexte** : les objets sur lesquels portent les macros sans argument.

| Commande | Objets du contexte |
|---|---|
| check d'un hôte | l'hôte |
| check d'un service | le service et son hôte |
| event handler, OCSP, OCHP | l'hôte, et le service pour un service |
| notification | l'hôte, le service pour un service, et le contact notifié ; la commande est lancée une fois par contact |

Le contexte contient aussi un groupe et un contact par défaut : `$HOSTGROUPALIAS$` porte sur le premier groupe de l'hôte, `$CONTACTEMAIL$` dans un check sur le premier contact de l'objet. « Premier » veut dire ici « l'un d'eux, pris au hasard » : ces macros ne sont fiables que si l'objet a un seul groupe ou un seul contact.

Une macro qui n'a pas de sens dans le contexte vaut une chaîne vide : `$SERVICESTATE$` dans le check d'un hôte, `$NOTIFICATIONTYPE$` en dehors d'une notification.

Les event handlers d'un hôte ou d'un service supervisé par l'agent CMA sont exécutés par l'agent, pas par `Engine`. `Engine` remplace leurs macros quand il envoie la configuration à l'agent, sauf `$HOSTSTATE$`, `$HOSTSTATETYPE$` et `$HOSTATTEMPT$` (hôte), `$SERVICESTATE$`, `$SERVICESTATETYPE$` et `$SERVICEATTEMPT$` (service) : leur valeur n'est connue qu'au moment où l'event handler se déclenche, c'est donc l'agent qui les remplace.

Deux limites : seules les macros d'état de l'objet sont laissées à l'agent, si bien que `$HOSTSTATE$` dans l'event handler d'un service garde la valeur qu'il avait à l'envoi de la configuration ; et ces macros doivent être écrites dans la ligne de la commande elle-même. Passées en argument (`ehsvc!$SERVICESTATE$` avec une commande `script $ARG1$`), elles perdent leurs `$` au nettoyage de `$ARG1$` et l'agent reçoit `script SERVICESTATE`.

Les notes et les URLs (`notes`, `notes_url`, `action_url`) des hôtes, des services et de leurs groupes ne sont pas des commandes : leurs macros sont remplacées quand on les lit par `$HOSTNOTES$`, `$SERVICENOTESURL$`, etc.

### Viser un autre objet ou un groupe

Une macro standard ou personnalisée peut prendre un ou deux arguments, séparés par `:`, pour porter sur un autre objet que celui du contexte :

| Forme | Valeur | Exemple |
|---|---|---|
| `$X$` | l'objet du contexte | `$HOSTSTATE$` |
| `$X:hôte$` | l'hôte nommé (macros d'hôte) | `$HOSTSTATE:srv-db$` |
| `$X:hôte:service$` | le service nommé (macros de service) | `$SERVICESTATE:srv-db:mysql$` |
| `$X::service$` | le service nommé de l'hôte du contexte | `$SERVICESTATE::mysql$` |
| `$X:contact$` | le contact nommé (macros de contact) | `$CONTACTEMAIL:jdoe$` |
| `$X:groupe:séparateur$` | la valeur de chaque membre du groupe, séparées par `séparateur` | `$HOSTADDRESS:hg-web:,$` |
| `$X:groupe$` | le groupe nommé (macros de groupe) | `$HOSTGROUPALIAS:hg-web$` |

La forme de groupe marche avec les groupes d'hôtes pour les macros d'hôte, les groupes de services pour les macros de service, et les groupes de contacts pour les macros de contact. Les membres arrivent dans un ordre quelconque, et les valeurs vides sont sautées. Pour une macro de service, `$X:a:b$` désigne d'abord le service `b` de l'hôte `a` ; s'il n'existe pas, le groupe de services `a` avec le séparateur `b`.

Les macros sans objet (date et heure, totaux, notification, valeurs du poller) ignorent leurs arguments, sauf `$ISVALIDTIME$` et `$NEXTVALIDTIME$` qui prennent une timeperiod. Les macros de ressources et les `$ARGn$` n'acceptent pas d'argument : avec un argument, elles valent une chaîne vide.

Un objet qui n'existe pas, ou une forme incorrecte, donne une chaîne vide. La cause est écrite au niveau `debug` dans le log `macros` d'`Engine`.

### Des macros dans les macros

Une valeur peut elle-même contenir des macros. Selon l'endroit où elle se trouve, ces macros sont remplacées ou recopiées telles quelles :

| La valeur… | Ses macros sont… |
|---|---|
| d'un argument (`check_foo!$_HOSTPORT$`) | remplacées, une fois, avant la ligne de commande |
| d'une macro personnalisée (`$_HOSTURL$`) | remplacées, sur deux niveaux au plus |
| des notes et URLs (`$HOSTNOTES$`, `$SERVICEACTIONURL$`…) | remplacées, sur deux niveaux au plus |
| d'une macro de ressources (`$USER1$`) | recopiées telles quelles |
| de `$ARGn$` dans la ligne de commande | déjà remplacées quand l'argument a été lu ; le résultat n'est pas relu |
| de toute autre macro (sortie de check, alias, adresse…) | recopiées telles quelles |

**Arguments.** Chaque argument est lu avant la ligne de commande, et ses macros y sont remplacées : `check_http!$_HOSTPORT$` donne `$ARG1$` = `8080`. Dans la ligne de commande, `$ARG1$` insère ce résultat sans le relire.

**Macros personnalisées.** La valeur d'une macro personnalisée est relue, avec le même contexte : avec `_URL` = `http://$HOSTADDRESS$:$_HOSTPORT$/` sur l'hôte, `$_HOSTURL$` donne `http://10.0.0.1:8080/`. Elle peut contenir des macros standard, d'autres macros personnalisées (de l'hôte, du service ou du contact du contexte), des macros de ressources et des `$ARGn$`.

Cette relecture s'arrête au **deuxième niveau** de macros personnalisées imbriquées. Avec, sur un hôte :

| Variable | Valeur |
|---|---|
| `_TOP` | `$_HOSTMID$` |
| `_MID` | `$_HOSTDEEP$` |
| `_DEEP` | `$HOSTNAME$` |

`$_HOSTTOP$` vaut `$HOSTNAME$`, littéralement : la valeur de `_TOP` est relue (niveau 1), celle de `_MID` aussi (niveau 2), mais celle de `_DEEP` est recopiée sans être relue. Avec seulement `_MID` et `_DEEP`, `$_HOSTMID$` vaut bien le nom de l'hôte. Cette limite empêche aussi une variable qui se cite elle-même de boucler sans fin.

Dans la valeur d'une macro personnalisée, un `$…$` qui n'est pas une macro connue est **gardé tel quel**, alors qu'il disparaît dans une ligne de commande. Un filtre comme `name in ('MSSQL$SIG','MSSQL$RH')` passe ainsi intact. Pour qu'une macro inconnue disparaisse quand même, l'écrire `{{$X$}}` (voir [Caractères particuliers](#caractères-particuliers)).

**Notes et URLs.** Elles sont relues de la même façon, sur deux niveaux : `notes_url` = `http://wiki/$HOSTNAME$` donne l'URL de l'hôte, et des notes qui se citent l'une l'autre s'arrêtent au deuxième niveau.

**Macros de ressources et autres valeurs.** Leur valeur n'est jamais relue. Si `$USER9$=$HOSTADDRESS$`, `$USER9$` donne le texte `$HOSTADDRESS$`, pas l'adresse, y compris quand `$USER9$` est cité dans une macro personnalisée. De même, un `$` dans la sortie d'un check ne déclenche rien.

### Caractères particuliers

| Écriture | Résultat |
|---|---|
| `$$` | un `$` littéral |
| `$X$` avec `X` inconnu | rien dans une ligne de commande ; `$X$` gardé tel quel dans la valeur d'une macro personnalisée |
| `{{$X$}}` | la valeur de `X`, ou rien si `X` est inconnu, où que ce soit |
| un `$` sans `$` fermant | gardé tel quel, avec la fin de la ligne |

Avant d'être insérées, certaines valeurs sont **nettoyées** : les caractères de contrôle et ceux de `illegal_macro_output_chars` (par défaut `` `~$&|'"<> ``) en sont retirés. C'est toujours le cas pour les sorties et perfdata des checks (`$HOSTOUTPUT$`, `$LONGSERVICEOUTPUT$`…) et pour l'auteur et le commentaire des notifications. Dans les notifications, les event handlers et les commandes OCSP/OCHP, toutes les valeurs sont nettoyées. Dans un check, seules les sorties et perfdata le sont.

### Valeurs chiffrées

Si `Engine` a une clé de déchiffrement (fichier `/etc/centreon-engine/engine-context.json`), une valeur de macro qui commence par `encrypt::` est déchiffrée avant d'être insérée, et le préfixe `raw::` est retiré. Cela vaut pour toutes les macros, en pratique les macros de ressources et les macros personnalisées qui portent des mots de passe. Sans clé, ces valeurs sont insérées telles quelles.

### Macros dans l'environnement de la commande

Avec `enable_environment_macros=1`, `Engine` passe aussi les macros à la commande lancée, en variables d'environnement préfixées par `NAGIOS_` : `NAGIOS_HOSTNAME`, `NAGIOS_ARG1`, `NAGIOS__HOSTSNMPCOMMUNITY`… Ces valeurs-là ne sont pas relues : une macro personnalisée y garde ses `$…$`. Avec `use_large_installation_tweaks`, les totaux `$TOTAL*$` n'y figurent que s'ils ont déjà été calculés pour la commande.

### Identifiants d'événement et de problème

`$HOSTEVENTID$`, `$LASTHOSTEVENTID$`, `$SERVICEEVENTID$`, `$LASTSERVICEEVENTID$`, `$HOSTPROBLEMID$`, `$LASTHOSTPROBLEMID$`, `$SERVICEPROBLEMID$` et `$LASTSERVICEPROBLEMID$` lisent quatre identifiants portés par chaque hôte et chaque service. Ces macros sont leur seul usage : aucune logique d'`Engine`, rien dans `Broker` ni en base n'en dépend (le RPC d'`Engine` et `status.dat` ne font que les exposer).

- Un **événement** est un changement d'état, soft ou hard. À chacun, `last_event_id` reçoit l'ancien `current_event_id` et `current_event_id` reçoit `next_event_id++`.
- Un **problème** va de la sortie d'OK/UP au retour à OK/UP, quels que soient les changements entre les deux (WARNING ↔ CRITICAL). À la sortie d'OK/UP, `current_problem_id` reçoit `next_problem_id++` ; au retour, `last_problem_id` reçoit `current_problem_id` et `current_problem_id` revient à 0. Un script de notification se sert de `$SERVICEPROBLEMID$` pour distinguer un nouveau problème d'un problème en cours, et de `$LASTSERVICEPROBLEMID$` au rétablissement pour savoir quel problème est clos.

Tous démarrent à 0. Un premier résultat égal à l'état initial (OK par défaut) n'est pas un changement d'état et les laisse à 0. Exemple sur un seul service, sans qu'aucune autre ressource change d'état entre-temps :

| Résultat | `current_event_id` | `last_event_id` | `current_problem_id` | `last_problem_id` |
|---|---|---|---|---|
| départ | 0 | 0 | 0 | 0 |
| OK | 0 | 0 | 0 | 0 |
| CRITICAL | **1** | 0 | **1** | 0 |
| WARNING | **2** | 1 | 1 | 0 |
| OK | **3** | 2 | **0** | **1** |
| CRITICAL | **4** | 3 | **2** | 1 |

`next_event_id` et `next_problem_id` sont des compteurs **globaux au poller**, partagés par tous ses hôtes et services, qui démarrent à 1 : les identifiants d'une ressource sont croissants, avec des trous. Ils sont uniques par poller, pas sur la plateforme.

`retention.dat` sauvegarde les deux compteurs (section `program`) et les quatre identifiants de chaque ressource, et les relit au démarrage. L'identifiant de notification (`$HOSTNOTIFICATIONID$`, `$SERVICENOTIFICATIONID$`) suit le même chemin : son compteur est sauvegardé sous `next_notification_id`.

## Catalogue des macros

Les dates `LAST*` et `*STARTTIME` sont des horodatages Unix (secondes depuis 1970). Les durées d'exécution et latences sont en secondes, avec trois décimales. Les macros marquées « nettoyée » le sont toujours (voir [Caractères particuliers](#caractères-particuliers)).

### Hôte

Formes : `$X$`, `$X:hôte$`, `$X:groupe d'hôtes:séparateur$`.

| Macro | Valeur |
|---|---|
| `$HOSTNAME$` | nom de l'hôte |
| `$HOSTDISPLAYNAME$` | nom d'affichage |
| `$HOSTALIAS$` | alias |
| `$HOSTADDRESS$` | adresse |
| `$HOSTID$` | identifiant numérique |
| `$HOSTTIMEZONE$` | fuseau horaire de l'hôte |
| `$HOSTSTATE$`, `$HOSTSTATEID$` | état courant : `UP`, `DOWN`, `UNREACHABLE` ; `0`, `1`, `2` |
| `$LASTHOSTSTATE$`, `$LASTHOSTSTATEID$` | état précédent, mêmes valeurs |
| `$HOSTSTATETYPE$` | `HARD` ou `SOFT` |
| `$HOSTATTEMPT$`, `$MAXHOSTATTEMPTS$` | tentative courante, nombre maximum de tentatives |
| `$HOSTOUTPUT$` | sortie du dernier check, première ligne (nettoyée) |
| `$LONGHOSTOUTPUT$` | lignes suivantes de la sortie (nettoyée) |
| `$HOSTPERFDATA$` | perfdata du dernier check (nettoyée) |
| `$HOSTCHECKCOMMAND$` | commande de check configurée, avec ses arguments (`nom!arg1!…`) |
| `$HOSTCHECKTYPE$` | `ACTIVE` ou `PASSIVE` |
| `$HOSTEXECUTIONTIME$`, `$HOSTLATENCY$` | durée d'exécution et latence du dernier check |
| `$HOSTDURATION$`, `$HOSTDURATIONSEC$` | temps passé dans l'état courant : `1d 2h 3m 4s` ; en secondes |
| `$HOSTDOWNTIME$` | nombre de downtimes en cours (0 hors downtime) |
| `$HOSTPERCENTCHANGE$` | pourcentage de changement d'état (flapping), deux décimales |
| `$LASTHOSTCHECK$`, `$LASTHOSTSTATECHANGE$` | date du dernier check, du dernier changement d'état |
| `$LASTHOSTUP$`, `$LASTHOSTDOWN$`, `$LASTHOSTUNREACHABLE$` | dernière date où l'hôte était dans cet état |
| `$HOSTGROUPNAME$` | nom du premier groupe de l'hôte |
| `$HOSTGROUPNAMES$` | noms de tous ses groupes, séparés par des virgules |
| `$HOSTPARENTS$`, `$HOSTCHILDREN$` | noms des parents, des enfants, séparés par des virgules |
| `$HOSTNOTES$`, `$HOSTNOTESURL$`, `$HOSTACTIONURL$` | notes et URLs, leurs macros remplacées |
| `$HOSTNOTIFICATIONNUMBER$` | numéro de la notification courante du problème |
| `$HOSTNOTIFICATIONID$` | identifiant de la dernière notification |
| `$HOSTEVENTID$`, `$LASTHOSTEVENTID$`, `$HOSTPROBLEMID$`, `$LASTHOSTPROBLEMID$` | voir [Identifiants d'événement et de problème](#identifiants-dévénement-et-de-problème) |
| `$TOTALHOSTSERVICES$` | nombre de services de l'hôte |
| `$TOTALHOSTSERVICESOK$`, `…WARNING$`, `…UNKNOWN$`, `…CRITICAL$` | nombre de services de l'hôte dans cet état |
| `$_HOSTnom$` | variable personnalisée `_nom` de l'hôte |

`$HOSTGROUPNAME$` et `$HOSTGROUPNAMES$` sont des macros d'hôte : `$HOSTGROUPNAME:srv-db$` donne le premier groupe de l'hôte `srv-db`, pas le groupe `srv-db`.

### Groupe d'hôtes

Formes : `$X$` (premier groupe de l'hôte du contexte), `$X:groupe$`.

| Macro | Valeur |
|---|---|
| `$HOSTGROUPALIAS$` | alias du groupe |
| `$HOSTGROUPMEMBERS$` | noms des hôtes membres, séparés par des virgules |
| `$HOSTGROUPNOTES$`, `$HOSTGROUPNOTESURL$`, `$HOSTGROUPACTIONURL$` | notes et URLs du groupe, leurs macros remplacées |

### Service

Formes : `$X$`, `$X::service$`, `$X:hôte:service$`, `$X:groupe de services:séparateur$`.

| Macro | Valeur |
|---|---|
| `$SERVICEDESC$` | description (nom) du service |
| `$SERVICEDISPLAYNAME$` | nom d'affichage |
| `$SERVICEID$` | identifiant numérique |
| `$SERVICETIMEZONE$` | fuseau horaire du service |
| `$SERVICESTATE$`, `$SERVICESTATEID$` | état courant : `OK`, `WARNING`, `CRITICAL`, `UNKNOWN` ; `0`, `1`, `2`, `3` |
| `$LASTSERVICESTATE$`, `$LASTSERVICESTATEID$` | état précédent, mêmes valeurs |
| `$SERVICESTATETYPE$` | `HARD` ou `SOFT` |
| `$SERVICEATTEMPT$`, `$MAXSERVICEATTEMPTS$` | tentative courante, nombre maximum de tentatives |
| `$SERVICEISVOLATILE$` | `1` si le service est volatile, `0` sinon |
| `$SERVICEOUTPUT$` | sortie du dernier check, première ligne (nettoyée) |
| `$LONGSERVICEOUTPUT$` | lignes suivantes de la sortie (nettoyée) |
| `$SERVICEPERFDATA$` | perfdata du dernier check (nettoyée) |
| `$SERVICECHECKCOMMAND$` | commande de check configurée, avec ses arguments |
| `$SERVICECHECKTYPE$` | `ACTIVE` ou `PASSIVE` |
| `$SERVICEEXECUTIONTIME$`, `$SERVICELATENCY$` | durée d'exécution et latence du dernier check |
| `$SERVICEDURATION$`, `$SERVICEDURATIONSEC$` | temps passé dans l'état courant : `1d 2h 3m 4s` ; en secondes |
| `$SERVICEDOWNTIME$` | nombre de downtimes en cours |
| `$SERVICEPERCENTCHANGE$` | pourcentage de changement d'état (flapping), deux décimales |
| `$LASTSERVICECHECK$`, `$LASTSERVICESTATECHANGE$` | date du dernier check, du dernier changement d'état |
| `$LASTSERVICEOK$`, `$LASTSERVICEWARNING$`, `$LASTSERVICEUNKNOWN$`, `$LASTSERVICECRITICAL$` | dernière date où le service était dans cet état |
| `$SERVICEGROUPNAME$` | nom du premier groupe du service |
| `$SERVICEGROUPNAMES$` | noms de tous ses groupes, séparés par des virgules |
| `$SERVICENOTES$`, `$SERVICENOTESURL$`, `$SERVICEACTIONURL$` | notes et URLs, leurs macros remplacées |
| `$SERVICENOTIFICATIONNUMBER$` | numéro de la notification courante du problème |
| `$SERVICENOTIFICATIONID$` | identifiant de la dernière notification |
| `$SERVICEEVENTID$`, `$LASTSERVICEEVENTID$`, `$SERVICEPROBLEMID$`, `$LASTSERVICEPROBLEMID$` | voir [Identifiants d'événement et de problème](#identifiants-dévénement-et-de-problème) |
| `$_SERVICEnom$` | variable personnalisée `_nom` du service |

### Groupe de services

Formes : `$X$` (premier groupe du service du contexte), `$X:groupe$`.

| Macro | Valeur |
|---|---|
| `$SERVICEGROUPALIAS$` | alias du groupe |
| `$SERVICEGROUPMEMBERS$` | membres, sous la forme `hôte1,service1,hôte2,service2…` |
| `$SERVICEGROUPNOTES$`, `$SERVICEGROUPNOTESURL$`, `$SERVICEGROUPACTIONURL$` | notes et URLs du groupe, leurs macros remplacées |

### Contact

Formes : `$X$`, `$X:contact$`, `$X:groupe de contacts:séparateur$`.

| Macro | Valeur |
|---|---|
| `$CONTACTNAME$` | nom du contact |
| `$CONTACTALIAS$` | alias |
| `$CONTACTEMAIL$` | adresse e-mail |
| `$CONTACTPAGER$` | pager (téléphone) |
| `$CONTACTADDRESS1$` … `$CONTACTADDRESS6$` | adresses supplémentaires `address1` … `address6` |
| `$CONTACTTIMEZONE$` | fuseau horaire du contact |
| `$CONTACTGROUPNAME$` | nom du premier groupe du contact |
| `$CONTACTGROUPNAMES$` | noms de tous ses groupes, séparés par des virgules |
| `$_CONTACTnom$` | variable personnalisée `_nom` du contact |

### Groupe de contacts

Formes : `$X$` (premier groupe du contact du contexte), `$X:groupe$`.

| Macro | Valeur |
|---|---|
| `$CONTACTGROUPALIAS$` | alias du groupe |
| `$CONTACTGROUPMEMBERS$` | noms des contacts membres, séparés par des virgules |

### Notification

Vides en dehors d'une notification. Pas d'argument.

| Macro | Valeur |
|---|---|
| `$NOTIFICATIONTYPE$` | `PROBLEM`, `RECOVERY`, `ACKNOWLEDGEMENT`, `FLAPPINGSTART`, `FLAPPINGSTOP`, `FLAPPINGDISABLED`, `DOWNTIMESTART`, `DOWNTIMEEND`, `DOWNTIMECANCELLED` ou `CUSTOM` |
| `$NOTIFICATIONNUMBER$` | numéro de la notification pour ce problème |
| `$NOTIFICATIONISESCALATED$` | `1` si la notification est escaladée, `0` sinon |
| `$NOTIFICATIONRECIPIENTS$` | noms de tous les contacts notifiés, séparés par des virgules |
| `$NOTIFICATIONAUTHOR$` | auteur de l'acquittement, du downtime ou de la notification personnalisée (nettoyée) |
| `$NOTIFICATIONAUTHORNAME$`, `$NOTIFICATIONAUTHORALIAS$` | nom et alias du contact dont le nom ou l'alias est l'auteur, vides sinon (nettoyées) |
| `$NOTIFICATIONCOMMENT$` | commentaire de l'acquittement, du downtime ou de la notification personnalisée (nettoyée) |

### Date et heure

Calculées au moment du remplacement. `$SHORTDATETIME$` et `$DATE$` suivent `date_format` de la configuration (`us`, `euro`, `iso8601`, `strict-iso8601`).

| Macro | Valeur |
|---|---|
| `$LONGDATETIME$` | date et heure au format long (`Fri Oct 13 00:30:28 CDT 2026`) |
| `$SHORTDATETIME$` | date et heure au format court |
| `$DATE$`, `$TIME$` | date seule ; heure seule (`HH:MM:SS`) |
| `$TIMET$` | horodatage Unix |
| `$ISVALIDTIME:période[:t]$` | `1` si l'instant `t` (horodatage, maintenant par défaut) est dans la timeperiod `période`, `0` sinon |
| `$NEXTVALIDTIME:période[:t]$` | prochain instant valide de la timeperiod à partir de `t`, au format de `$TIME$` ; l'instant 0 si la période n'en a aucun |

### Totaux

Comptés sur les hôtes et services du **contact du contexte** (ceux dont il est contact, directement ou par un groupe), ou de tout le poller s'il n'y a pas de contact. Pas d'argument. Un hôte UP ou un service OK n'est compté que s'il a déjà été vérifié. Un problème est **non traité** (`UNHANDLED`) sauf si la ressource est en downtime, acquittée, ou si ses checks actifs sont désactivés ; le problème d'un service dont l'hôte est DOWN ou UNREACHABLE est considéré comme traité.

| Macro | Valeur |
|---|---|
| `$TOTALHOSTSUP$`, `$TOTALHOSTSDOWN$`, `$TOTALHOSTSUNREACHABLE$` | nombre d'hôtes dans cet état |
| `$TOTALHOSTSDOWNUNHANDLED$`, `$TOTALHOSTSUNREACHABLEUNHANDLED$` | parmi eux, les problèmes non traités |
| `$TOTALHOSTPROBLEMS$`, `$TOTALHOSTPROBLEMSUNHANDLED$` | hôtes DOWN ou UNREACHABLE ; parmi eux, non traités |
| `$TOTALSERVICESOK$`, `$TOTALSERVICESWARNING$`, `$TOTALSERVICESCRITICAL$`, `$TOTALSERVICESUNKNOWN$` | nombre de services dans cet état |
| `$TOTALSERVICESWARNINGUNHANDLED$`, `$TOTALSERVICESCRITICALUNHANDLED$`, `$TOTALSERVICESUNKNOWNUNHANDLED$` | parmi eux, les problèmes non traités |
| `$TOTALSERVICEPROBLEMS$`, `$TOTALSERVICEPROBLEMSUNHANDLED$` | services WARNING, CRITICAL ou UNKNOWN ; parmi eux, non traités |

### Valeurs du poller

Les mêmes pour toutes les commandes. Pas d'argument.

| Macro | Valeur |
|---|---|
| `$POLLERNAME$`, `$POLLERID$` | nom et identifiant du poller |
| `$ADMINEMAIL$`, `$ADMINPAGER$` | `admin_email` et `admin_pager` de la configuration |
| `$MAINCONFIGFILE$` | chemin de `centengine.cfg` |
| `$RESOURCEFILE$` | chemin du premier fichier de ressources |
| `$COMMANDFILE$` | chemin du fichier de commandes externes |
| `$LOGFILE$`, `$STATUSDATAFILE$`, `$RETENTIONDATAFILE$` | chemins du log, de `status.dat`, de `retention.dat` |
| `$TEMPFILE$`, `$TEMPPATH$` | `/tmp/centengine.tmp`, `/tmp` |
| `$HOSTPERFDATAFILE$`, `$SERVICEPERFDATAFILE$` | toujours vides : `Engine` n'écrit pas de fichiers de perfdata |
| `$PROCESSSTARTTIME$` | date de démarrage d'`Engine` |
| `$EVENTSTARTTIME$` | date à laquelle `Engine` a commencé à traiter les événements |

## Fonctionnement interne

Les sections numérotées qui suivent décrivent l'implémentation, pour les développeurs.

## 1. Le contexte `macro_context`

Une évaluation se fait toujours dans un **contexte**, `macro_context`
(`macros/macro_context.hh`). Chaque appelant déclare le sien, en variable
locale : il n'existe pas de contexte global, et rien ne passe d'une
évaluation à la suivante. Le contexte contient :

- `argv` : les valeurs de `$ARG1$`…`$ARG32$` de la commande en cours ;
- les **objets du contexte** `host_ptr`, `service_ptr`, `contact_ptr`,
  `hostgroup_ptr`, `servicegroup_ptr`, `contactgroup_ptr` : les objets sur
  lesquels portent les macros sans argument ;
- `notification` : les valeurs de la notification en cours
  (`notification_values`), présentes seulement pendant l'envoi d'une
  notification :
  - `type`, `number`, `is_escalated` ;
  - `recipients`, `author`, `author_name`, `author_alias`, `comment` ;
- deux **caches** : `summary` pour les 16 macros `$TOTAL*$`, et
  `host_services` pour les 5 macros `$TOTALHOSTSERVICES*$` de l'hôte du
  contexte.

Les méthodes `set_host()`, `set_service()` et `set_contact()` posent un objet
et ce qui en découle :

| Méthode | Effet |
|---|---|
| `set_host(hst)` | `host_ptr` = l'hôte ; `hostgroup_ptr` = son premier groupe d'hôtes ; `contact_ptr` et `contactgroup_ptr` = son premier contact et son premier groupe de contacts, s'il en a ; vide le cache `host_services` |
| `set_service(svc)` | `service_ptr` = le service ; `servicegroup_ptr` = son premier groupe de services ; `contact_ptr` et `contactgroup_ptr` = son premier contact et son premier groupe de contacts, s'il en a |
| `set_contact(cntct)` | `contact_ptr` = le contact ; `contactgroup_ptr` = son premier groupe ; vide le cache `summary`, car les `$TOTAL*$` dépendent du contact |

Le « premier » groupe ou contact est lu dans une table de hachage : c'est un
élément quelconque.

## 2. Préparation du contexte par l'appelant

| Appelant | Contexte rempli |
|---|---|
| check d'hôte (`checker.cc`, `host::get_check_command_line()`) | `set_host` |
| check de service (`service::get_check_command_line()`) | `set_host` + `set_service` |
| event handlers, OCSP et OCHP (`sehandlers.cc`, `service.cc`) | `set_host`, plus `set_service` pour un service |
| notification (`notification::execute()`, `notification.cc`) | `set_host` de la ressource, plus `set_service` pour un service, puis `notification`, puis `set_contact` pour **chaque** contact |
| connecteur (`applier/connector.cc`) | rien : seules les macros sans objet sont utiles |
| commandes envoyées à l'agent CMA (`modules/opentelemetry/src/conf_helper.cc`) | un contexte par objet : `set_host`, plus `set_service` pour un service ; pour les event handlers, les macros d'état sont ajoutées à `kept_macros` |

Ensuite `set_arguments()` découpe la commande configurée,
`check_foo!arg1!arg2`, sur les `!` (`macros::split_arguments()` : le nom est
sauté, `\` échappe le caractère suivant, 32 arguments au plus), **évalue les
macros de chaque argument** et range le résultat dans `argv`. La ligne de
commande elle-même est évaluée après, par `macros::process_macros()`
(directement, ou via `command::process_cmd()`), et c'est là que `$ARGn$` est
remplacé.

Les commandes de notification d'un contact n'ont pas d'arguments : elles sont
configurées par leur seul nom. Leurs `$ARGn$` sont donc vides.

Avec `enable_environment_macros`, les connecteurs `raw` et `raw_v2` exportent aussi toutes les macros de la
table dans l'environnement de la commande (`NAGIOS_HOSTNAME`…), avec les
variables custom de l'hôte, du service et du contact. Avec
`use_large_installation_tweaks`, les `$TOTAL*$` n'y figurent que si elles sont
déjà en cache.

## 3. Évaluation d'une macro

`macros::process_macros()` (`macros/process.cc`) parcourt la ligne : `$$`
donne un `$`, un `$` sans `$` fermant est gardé avec la fin de la ligne, et chaque `$…$` ou `{{$…$}}` est
passé à `macros::value()` (`macros/resolve.cc`). Le nom est
découpé sur `:` en trois parties au plus, `NOM:arg1:arg2` :

- sans argument, la macro porte sur l'objet du **contexte** ;
- avec `arg1` seul, c'est une macro **à la demande** sur l'objet nommé
  (`$HOSTSTATE:srv1$`, `$SERVICESTATE:srv1:ping$`) ;
- avec `arg1` et `arg2`, c'est une **concaténation sur un groupe**, `arg2`
  étant le séparateur (`$HOSTSTATE:hg_web:,$`). Pour les services,
  `arg1:arg2` est d'abord cherché comme un couple hôte/service, puis comme
  un groupe de services et un séparateur.

Les macros qui ont un identifiant (`MACRO_HOSTNAME`…) sont décrites par une
**table de descripteurs** (`macros/descriptors.cc`). `find_descriptor()` y
cherche le nom de la macro : s'il y est, `table_value()` calcule la
valeur à partir du descripteur ; sinon, `variable_name_value()` traite
les macros dont le nom n'est pas fixe et qui ne peuvent donc pas être dans la
table (`$ARGn$`, `$CONTACTADDRESSn$`, variables custom, macros utilisateur
comme `$USERn$`). Un descripteur donne le
nom de la macro, sa **famille**, s'il faut nettoyer sa valeur, et la fonction
qui calcule cette valeur sur un objet (le *getter*). La famille dit sur quoi
porte la macro, donc comment trouver l'objet.

```mermaid
flowchart TD
    A["process_macros(ligne)"] --> B{"jeton $…$"}
    B -->|"$$"| B1["« $ » littéral"]
    B -->|"$NOM:arg1:arg2$"| C["value()<br/>découpage sur « : »"]

    C --> D{"find_descriptor(NOM)<br/>NOM est-il dans la table<br/>des descripteurs ?"}
    D -->|"oui : macro de la table"| E["table_value()<br/>selon la famille du descripteur"]
    D -->|"non : nom variable"| F{"variable_name_value()<br/>préfixe"}

    F -->|"ARGn"| F1["argv[n-1]<br/>(déjà évalué par set_arguments)"]
    F -->|"CONTACTADDRESSn"| R1
    F -->|"_HOST… _SERVICE… _CONTACT…"| R1
    F -->|"macro utilisateur<br/>($USERn$, $NOM$…)"| F5["users() de la configuration<br/>(fichier de ressources)"]
    F -->|sinon| F6["macro inconnue : valeur vide"]

    E -->|"hôte, service, contact,<br/>groupes"| R1{"resolve()<br/>arguments"}
    E -->|"date/heure"| P3["heure courante, ou<br/>$ISVALIDTIME:tp:t$ / $NEXTVALIDTIME:tp:t$"]
    E -->|"notification"| P1["mac.notification"]
    E -->|"statiques"| P2["lues dans la configuration<br/>ou l'état d'Engine"]
    E -->|"résumé $TOTAL*$"| P4["cache summary vide ?<br/>→ comptage, filtré par contact_ptr,<br/>les 16 compteurs mis en cache"]

    R1 -->|aucun| R2["objet du contexte"]
    R1 -->|arg1| R3["objet cherché par son nom"]
    R1 -->|"arg1 + séparateur"| R4["chaque membre du groupe,<br/>valeurs non vides jointes<br/>par le séparateur"]
    R2 --> S["getter sur l'objet<br/>(variable custom, adresse n…)"]
    R3 --> S
    R4 --> S

    S --> Z["déchiffrement : « encrypt::… » déchiffré,<br/>« raw::… » sans son préfixe"]
    P1 --> Z
    P2 --> Z
    P3 --> Z
    P4 --> Z
    F1 --> Z
    F5 --> Z
    Z --> Z2["nettoyage des caractères interdits<br/>si l'appelant le demande<br/>ou si le descripteur l'exige"]
    Z2 --> A
```

Le **nettoyage** retire les caractères de contrôle ASCII et les
`illegal_output_chars` de la configuration. L'appelant le demande avec
`STRIP_ILLEGAL_MACRO_CHARS` (notifications, event handlers, OCSP/OCHP), et
certaines macros l'exigent toujours : les sorties et perfdata des checks,
l'auteur et le commentaire des notifications.

Une macro qui ne se résout pas (`value()` rend `std::nullopt`) disparaît de la ligne, sauf si `macro_context::custom_macro_depth` est positif, c'est-à-dire dans la valeur d'une macro personnalisée en cours de développement : elle y est recopiée telle quelle. La forme `{{$X$}}` disparaît toujours.

Une macro dont le nom figure dans `macro_context::kept_macros` n'est pas résolue : sa balise, `$X$` ou `{{$X$}}`, est recopiée telle quelle, sans nettoyage. Dans un argument, la balise est bien gardée par `set_arguments()`, mais la valeur de `$ARGn$` est ensuite nettoyée comme les autres et perd ses `$`. Seul `conf_helper.cc` remplit cet ensemble, pour les macros d'état que l'agent CMA résout lui-même.

Deux familles relisent leur valeur avec `process_macros()`, dans le même contexte : les variables personnalisées (`custom_variable_value()`, compteur `custom_macro_depth`, limite `MAX_CUSTOM_MACRO_RECURSION_DEPTH` = 2) et les notes et URLs (`recursive_string()`, compteur `notes_macro_depth`, limite `MAX_NOTES_MACRO_RECURSION_DEPTH` = 2). Chaque niveau est compté par un `depth_guard`, qui décrémente même si une exception est levée. Au-delà de la limite, la valeur est rendue sans être relue. Aucune autre valeur n'est relue : ni celle d'une macro utilisateur, ni celle de `$ARGn$` (déjà évaluée par `set_arguments()`).

### Syntaxe, cas par cas

La configuration interdit les noms vides : un argument vide ne désigne donc
jamais un objet nommé. Il veut dire « l'objet du contexte », ou bien c'est
une erreur. Une erreur donne une valeur vide, et sa cause est journalisée en
`debug` sur le logger `macros`.

Dans les tableaux, `X` désigne le nom de la macro (`HOSTNAME`,
`CONTACTEMAIL`…). Par exemple, `$HOSTNAME:hg_web:,$` donne le nom de chaque
hôte du groupe `hg_web`, séparés par des virgules.

**Macros d'hôte et de contact** (`$HOSTNAME$`, `$CONTACTEMAIL$`,
`$_HOSTFOO$`, `$_CONTACTFOO$`, `$CONTACTADDRESSn$`…)

| Forme | Sens |
|---|---|
| `$X$`, `$X::$` | l'objet du contexte |
| `$X:nom$` | l'objet `nom` |
| `$X:groupe:sép$` | les membres du groupe d'hôtes ou de contacts `groupe`, valeurs séparées par `sép` |
| `$X::sép$` | erreur : le nom du groupe manque |

**Macros de service** (`$SERVICESTATE$`, `$_SERVICEFOO$`…)

| Forme | Sens |
|---|---|
| `$X$`, `$X::$` | le service du contexte |
| `$X::desc$` | le service `desc` de l'hôte du contexte |
| `$X:hôte:desc$` | le service `desc` de l'hôte `hôte` |
| `$X:groupe:sép$` | si aucun service `(groupe, sép)` n'existe : les membres du groupe de services `groupe`, valeurs séparées par `sép` |
| `$X:hôte$` | erreur : une description de service ou un séparateur est attendu |

**Macros de groupe** (`$HOSTGROUPALIAS$`, `$SERVICEGROUPMEMBERS$`,
`$CONTACTGROUPALIAS$`…)

| Forme | Sens |
|---|---|
| `$X$` | le groupe du contexte : le premier groupe de l'hôte, du service ou du contact |
| `$X:groupe$` | le groupe `groupe` ; `arg2` est ignoré |

**Macros sans objet** (date et heure, statiques, `$TOTAL*$`, notification) :
les arguments sont ignorés, sauf pour `$ISVALIDTIME:période[:t]$` et
`$NEXTVALIDTIME:période[:t]$`, où `t` est un horodatage (l'heure courante par
défaut).

**`$ARGn$` et macros utilisateur** (`$USERn$`, `$CENTREONPLUGINS$`…) : elles
ne prennent pas d'argument ; avec des arguments, leur valeur est vide.

Dans une forme de groupe, les membres arrivent dans un ordre quelconque, et
les valeurs vides sont sautées.

## 4. Valeurs, caches et recalculs

| Famille | D'où vient la valeur | Durée de vie |
|---|---|---|
| statiques (`$ADMINEMAIL$`, `$POLLERNAME$`…) | lue dans la configuration ou l'état d'Engine, à chaque appel | aucune mise en cache |
| macros utilisateur (`$USERn$`, `$CENTREONPLUGINS$`…) | `users()` de la configuration (fichier de ressources), lu à chaque appel | aucune mise en cache : un rechargement est pris en compte aussitôt |
| `$ARGn$` | `argv`, évalué par `set_arguments()` | une commande |
| notification (`$NOTIFICATIONTYPE$`…) | `notification`, rempli par `notification::execute()` | une notification |
| hôte, service, contact, groupes | getter sur l'objet, **à chaque appel** | aucune mise en cache |
| `$TOTALHOSTSERVICES*$` | les services de l'hôte ; en cache dans `host_services` pour l'hôte du contexte | jusqu'au prochain `set_host` ; sur un autre hôte (`$TOTALHOSTSERVICES:h2$`), recalculé à chaque appel |
| résumé `$TOTAL*$` (16 macros) | les hôtes et services du contact du contexte, ou de tout le poller sans contact ; en cache dans `summary` | jusqu'au prochain `set_contact`, donc recalculé pour chaque contact d'une notification |
| date/heure | calcul à chaque appel | aucune |
| `$_HOST…$`, `$_SERVICE…$`, `$_CONTACT…$` | variables custom de l'objet, à chaque appel | aucune |

### Le périmètre d'un contact pour les `$TOTAL*$`

Avec un contact dans le contexte, les `$TOTAL*$` ne comptent que les hôtes et
services dont il est contact, directement ou par un groupe de contacts.
Chaque contact garde la liste de ces objets (`contact::get_notified_objects()`)
et ne la recalcule que lorsque `notifier::contacts_version` a changé. Cette
version est incrémentée chaque fois que les contacts des ressources peuvent
changer :

- une ressource est câblée (`notifier::resolve_pointers()`) ;
- une ressource quitte `host::hosts` ou `service::services`, ou est détruite ;
- les membres d'un groupe de contacts changent, ou un contact est supprimé ;
- l'état de la configuration est vidé.

Le contact ne lit donc jamais un pointeur périmé. À 220 000 objets, le calcul
des `$TOTAL*$` pour un contact passe ainsi d'environ 9 ms à 15 µs.

### Problèmes « non traités »

Les macros `$TOTAL*UNHANDLED$` comptent un problème comme non traité sauf si
la ressource est en downtime (`scheduled_downtime_depth > 0`), acquittée, ou
si ses checks actifs sont désactivés. Le problème d'un service dont l'hôte
est DOWN ou UNREACHABLE est considéré comme traité.

## 5. Organisation du code

Le module `engine/macros/` a son propre `CMakeLists.txt`.

| Fichier | Contenu |
|---|---|
| `macro_context.{hh,cc}` | `macro_context`, `notification_values`, `set_host()`, `set_service()`, `set_contact()` |
| `defines.hh` | les identifiants `MACRO_*`, `MAX_COMMAND_ARGUMENTS`, `MAX_CUSTOM_MACRO_RECURSION_DEPTH`, `MAX_NOTES_MACRO_RECURSION_DEPTH`, `MACRO_ENV_VAR_PREFIX`, `STRIP_ILLEGAL_MACRO_CHARS`, la taille des caches |
| `descriptors.{hh,cc}` | la table des macros à identifiant : `descriptor`, `find_descriptor()`, `all_descriptors()`, les getters et la mise en forme des valeurs |
| `resolve.{hh,cc}` | `value()`, `table_value()` : arguments, objet du contexte, nommé ou groupe, autres macros, déchiffrement, nettoyage |
| `summary.{hh,cc}` | `generate_summary_macros()` : le comptage des `$TOTAL*$` |
| `process.{hh,cc}` | `process_macros()`, `strip_illegal_macro_chars()` |

Le module est une bibliothèque `OBJECT`, `engine_macros`, dont les objets
sont intégrés à `cce_core`. Les macros lisent les objets du cœur (hôtes,
services, contacts, configuration), et le cœur appelle les macros : une
bibliothèque statique demanderait un cycle d'édition de liens, que CMake
refuse quand `cce_core` est partagée.

`macro_context` et `notification_values` sont dans `com::centreon::engine`,
les fonctions du module dans `com::centreon::engine::macros`. Les constantes
de `defines.hh` sont des macros du préprocesseur.

Pour **ajouter une macro à identifiant** : lui donner un identifiant dans
`defines.hh` (et augmenter `MACRO_X_COUNT`), puis ajouter son descripteur dans
la table, triée par identifiant (un `static_assert` le vérifie). Le golden
doit ensuite être régénéré (voir la section suivante).

## 6. Tests

Le test `MacroGolden.AllMacros` (`engine/tests/macros/golden.cc`) compare
l'évaluation de toutes les macros à un fichier de référence,
`engine/tests/macros/golden.txt` (environ 7 000 lignes) :

- chaque macro de la table, et les familles hors table, sous 13 formes
  (`$X$`, `$X:h2$`, `$X:h2:s$`, `$X::s$`, `$X:hg:#$`…), dans 3 contextes :
  aucun objet, la notification d'un hôte à un contact, la notification d'un
  service à un contact ;
- le nettoyage des caractères, les timeperiods, et les lignes de commande
  de check complètes.

Les membres d'un groupe arrivent dans un ordre quelconque : les sorties de
groupe et des macros `*MEMBERS` sont triées avant comparaison.

Pour régénérer la référence, depuis `build/` :

```bash
MACROS_GOLDEN_UPDATE=1 tests/ut_engine --gtest_filter='MacroGolden.*'
```

Une modification de `golden.txt` doit toujours être justifiée dans le message
de commit : c'est un changement de comportement visible des utilisateurs.

Les autres tests des macros sont dans `engine/tests/macros/pbmacro*.cc`
(`Macro.*`).

## 7. Mesures

Les chiffres viennent de `macros_bench` (`engine/benchmark/macros.cc`) :

- build `RelWithDebInfo` (`-O2`), machine de développement (22 cœurs,
  4,5 GHz), processus épinglé sur un cœur ;
- poller de 1 000 hôtes, 10 000 services et 100 contacts ;
- valeur retenue : médiane du temps CPU sur 3 répétitions.

```bash
taskset -c 2 build/engine/benchmark/macros_bench --benchmark_repetitions=3 \
    --benchmark_report_aggregates_only=true
```

Deux séries sont données :

- **avant** : le code d'avant la refonte (commit `6fb3d8b20a`) ;
- **après** : le code refondu (commit `bc95675116`).

Ce n'est pas une comparaison ABBA, car le binaire d'avant n'existe plus : un
écart de 5 à 6 % n'est pas significatif. Pour comparer une nouvelle
implémentation, rejouer la même commande sur la même machine, en alternant
les deux binaires.

### 7.1 Macros standard, par famille

Chaque macro est évaluée seule (`$NOM$`), avec un contexte complet (hôte,
service, contact et notification posés).

Avant (les familles étaient alors celles des anciens handlers) :

| Famille | Macros | Min | Médiane | Max |
|---|---:|---:|---:|---:|
| hôte | 41 | 76 ns | 158 ns | 271 ns |
| service | 44 | 60 ns | 174 ns | 403 ns |
| contact | 5 | 68 ns | 76 ns | 150 ns |
| groupes (hôtes, services, contacts) | 18 | 71 ns | 128 ns | 271 ns |
| notification | 8 | 68 ns | 120 ns | 146 ns |
| statiques | 14 | 51 ns | 102 ns | 191 ns |
| date/heure | 7 | 62 ns | 175 ns | 265 ns |
| résumé `$TOTAL*$` (en cache) | 16 | 93 ns | 104 ns | 190 ns |

Après (familles de la table des descripteurs) :

| Famille | Macros | Min | Médiane | Max |
|---|---:|---:|---:|---:|
| hôte | 47 | 38 ns | 47 ns | 122 ns |
| service | 40 | 38 ns | 48 ns | 215 ns |
| contact | 7 | 45 ns | 46 ns | 58 ns |
| groupes (hôtes, services, contacts) | 12 | 42 ns | 44 ns | 226 ns |
| notification | 8 | 38 ns | 47 ns | 102 ns |
| statiques | 16 | 36 ns | 47 ns | 77 ns |
| date/heure | 7 | 48 ns | 164 ns | 274 ns |
| résumé `$TOTAL*$` (en cache) | 16 | 40 ns | 45 ns | 48 ns |

### 7.2 Autres formes, macros coûteuses et parcours complets

- `BM_Group/<macro>/<N>` : concaténation sur un groupe de N membres.
- `BM_SummaryComputed/0|1` : les 16 `$TOTAL*$` recalculés (cache vidé),
  sans puis avec filtrage par contact.
- `BM_Cleaning/0|1` : `$SERVICEOUTPUT$ $SERVICEPERFDATA$` sans puis avec le
  nettoyage des caractères.
- `BM_ServiceCheckCommand`, `BM_HostCheckCommand` : contexte, arguments et
  ligne de commande, comme pour un check.
- `BM_NotificationLine` : la ligne de mail Centreon par défaut, évaluée pour
  un contact.

| Bench | Avant | Après |
|---|---:|---:|
| `BM_Other/ARG1` | 203 ns | 48 ns |
| `BM_Other/USER1` | 156 ns | 64 ns |
| `BM_Other/user_macro` | 175 ns | 68 ns |
| `BM_Other/custom_host` | 148 ns | 51 ns |
| `BM_Other/custom_service` | 161 ns | 51 ns |
| `BM_Other/custom_contact` | 162 ns | 54 ns |
| `BM_Other/CONTACTADDRESS1` | 159 ns | 53 ns |
| `BM_Other/unknown` | 149 ns | 50 ns |
| `BM_Other/dollar_escape` | 13 ns | 12 ns |
| `BM_Other/no_macro` | 31 ns | 53 ns |
| `BM_OnDemand/HOSTSTATE` | 85 ns | 63 ns |
| `BM_OnDemand/SERVICESTATE` | 85 ns | 80 ns |
| `BM_OnDemand/SERVICESTATE_current_host` | 84 ns | 71 ns |
| `BM_OnDemand/CONTACTEMAIL` | 85 ns | 64 ns |
| `BM_OnDemand/custom_host` | 140 ns | 65 ns |
| `BM_Group/HOSTNAME/10` | 1,05 µs | 230 ns |
| `BM_Group/HOSTNAME/100` | 9,31 µs | 1,58 µs |
| `BM_Group/HOSTNAME/1000` | 100 µs | 17,5 µs |
| `BM_Group/custom_host/10` | 271 ns | 288 ns |
| `BM_Group/custom_host/100` | 1,41 µs | 1,98 µs |
| `BM_Group/custom_host/1000` | 13 µs | 20,3 µs |
| `BM_Group/SERVICESTATE/10` | 312 ns | 245 ns |
| `BM_Group/SERVICESTATE/100` | 2,14 µs | 1,44 µs |
| `BM_Group/SERVICESTATE/1000` | 25 µs | 14,6 µs |
| `BM_Group/CONTACTEMAIL/10` | 303 ns | 295 ns |
| `BM_Group/CONTACTEMAIL/100` | 1,78 µs | 1,64 µs |
| `BM_SummaryComputed/0` | 292 µs | 179 µs |
| `BM_SummaryComputed/1` | 145 µs | 865 ns |
| `BM_HostTotalsComputed` | 317 ns | 76 ns |
| `BM_Cleaning/0` | 657 ns | 546 ns |
| `BM_Cleaning/1` | 660 ns | 529 ns |
| `BM_ServiceCheckCommand` | 1,71 µs | 442 ns |
| `BM_HostCheckCommand` | 1,56 µs | 450 ns |
| `BM_NotificationLine` | 2,98 µs | 1,82 µs |

Remarques :

- avant la refonte, `BM_OnDemand/custom_host` et `BM_Group/custom_host/*`
  mesuraient un chemin en erreur : ces macros renvoyaient une chaîne vide
  (bug corrigé depuis). Les deux séries ne sont pas comparables ;
- `BM_Other/no_macro` est plus lent : `process_macros()` renvoie désormais une
  nouvelle chaîne, alors que le bench réutilisait son tampon. Les vrais
  appelants partaient déjà d'une chaîne neuve ;
- `BM_SummaryComputed/1` ne parcourt plus que les objets du contact, dont la
  liste est en cache.

<details>
<summary>Détail des 153 macros standard (<code>BM_MacroX/&lt;id&gt;/&lt;NOM&gt;</code>)</summary>

| Bench | Avant | Après |
|---|---:|---:|
| `0/HOSTNAME` | 131 ns | 40 ns |
| `1/HOSTALIAS` | 132 ns | 40 ns |
| `2/HOSTADDRESS` | 135 ns | 41 ns |
| `3/SERVICEDESC` | 134 ns | 41 ns |
| `4/SERVICESTATE` | 60 ns | 40 ns |
| `5/SERVICESTATEID` | 137 ns | 38 ns |
| `6/SERVICEATTEMPT` | 139 ns | 38 ns |
| `7/LONGDATETIME` | 265 ns | 274 ns |
| `8/SHORTDATETIME` | 243 ns | 251 ns |
| `9/DATE` | 179 ns | 164 ns |
| `10/TIME` | 175 ns | 170 ns |
| `11/TIMET` | 62 ns | 48 ns |
| `12/LASTHOSTCHECK` | 142 ns | 42 ns |
| `13/LASTSERVICECHECK` | 139 ns | 52 ns |
| `14/LASTHOSTSTATECHANGE` | 142 ns | 41 ns |
| `15/LASTSERVICESTATECHANGE` | 141 ns | 41 ns |
| `16/HOSTOUTPUT` | 154 ns | 38 ns |
| `17/SERVICEOUTPUT` | 403 ns | 207 ns |
| `18/HOSTPERFDATA` | 127 ns | 39 ns |
| `19/SERVICEPERFDATA` | 311 ns | 215 ns |
| `20/CONTACTNAME` | 68 ns | 45 ns |
| `21/CONTACTALIAS` | 71 ns | 46 ns |
| `22/CONTACTEMAIL` | 76 ns | 45 ns |
| `23/CONTACTPAGER` | 77 ns | 53 ns |
| `24/ADMINEMAIL` | 71 ns | 77 ns |
| `25/ADMINPAGER` | 51 ns | 39 ns |
| `26/HOSTSTATE` | 76 ns | 57 ns |
| `27/HOSTSTATEID` | 156 ns | 54 ns |
| `28/HOSTATTEMPT` | 158 ns | 51 ns |
| `29/NOTIFICATIONTYPE` | 69 ns | 53 ns |
| `30/NOTIFICATIONNUMBER` | 68 ns | 48 ns |
| `31/HOSTEXECUTIONTIME` | 229 ns | 118 ns |
| `32/SERVICEEXECUTIONTIME` | 227 ns | 113 ns |
| `33/HOSTLATENCY` | 235 ns | 111 ns |
| `34/SERVICELATENCY` | 232 ns | 108 ns |
| `35/HOSTDURATION` | 271 ns | 104 ns |
| `36/SERVICEDURATION` | 256 ns | 113 ns |
| `37/HOSTDURATIONSEC` | 83 ns | 57 ns |
| `38/SERVICEDURATIONSEC` | 87 ns | 65 ns |
| `39/HOSTDOWNTIME` | 172 ns | 59 ns |
| `40/SERVICEDOWNTIME` | 162 ns | 53 ns |
| `41/HOSTSTATETYPE` | 80 ns | 49 ns |
| `42/SERVICESTATETYPE` | 79 ns | 48 ns |
| `43/HOSTPERCENTCHANGE` | 234 ns | 122 ns |
| `44/SERVICEPERCENTCHANGE` | 233 ns | 122 ns |
| `45/HOSTGROUPNAME` | 89 ns | 58 ns |
| `46/HOSTGROUPALIAS` | 91 ns | 51 ns |
| `47/SERVICEGROUPNAME` | 87 ns | 57 ns |
| `48/SERVICEGROUPALIAS` | 71 ns | 61 ns |
| `53/LASTSERVICEOK` | 173 ns | 52 ns |
| `54/LASTSERVICEWARNING` | 172 ns | 51 ns |
| `55/LASTSERVICEUNKNOWN` | 174 ns | 50 ns |
| `56/LASTSERVICECRITICAL` | 170 ns | 48 ns |
| `57/LASTHOSTUP` | 178 ns | 47 ns |
| `58/LASTHOSTDOWN` | 181 ns | 48 ns |
| `59/LASTHOSTUNREACHABLE` | 172 ns | 48 ns |
| `60/SERVICECHECKCOMMAND` | 209 ns | 75 ns |
| `61/HOSTCHECKCOMMAND` | 214 ns | 76 ns |
| `62/MAINCONFIGFILE` | 80 ns | 45 ns |
| `63/STATUSDATAFILE` | 107 ns | 66 ns |
| `64/HOSTDISPLAYNAME` | 175 ns | 53 ns |
| `65/SERVICEDISPLAYNAME` | 179 ns | 55 ns |
| `66/RETENTIONDATAFILE` | 101 ns | 68 ns |
| `68/TEMPFILE` | 96 ns | 70 ns |
| `69/LOGFILE` | 72 ns | 48 ns |
| `70/RESOURCEFILE` | 91 ns | 46 ns |
| `71/COMMANDFILE` | 104 ns | 67 ns |
| `72/HOSTPERFDATAFILE` | 81 ns | 43 ns |
| `73/SERVICEPERFDATAFILE` | 82 ns | 42 ns |
| `74/HOSTACTIONURL` | 94 ns | 48 ns |
| `75/HOSTNOTESURL` | 103 ns | 50 ns |
| `76/HOSTNOTES` | 93 ns | 43 ns |
| `77/SERVICEACTIONURL` | 175 ns | 43 ns |
| `78/SERVICENOTESURL` | 203 ns | 44 ns |
| `79/SERVICENOTES` | 243 ns | 43 ns |
| `80/TOTALHOSTSUP` | 190 ns | 45 ns |
| `81/TOTALHOSTSDOWN` | 112 ns | 40 ns |
| `82/TOTALHOSTSUNREACHABLE` | 93 ns | 42 ns |
| `83/TOTALHOSTSDOWNUNHANDLED` | 93 ns | 42 ns |
| `84/TOTALHOSTSUNREACHABLEUNHANDLED` | 94 ns | 41 ns |
| `85/TOTALHOSTPROBLEMS` | 105 ns | 45 ns |
| `86/TOTALHOSTPROBLEMSUNHANDLED` | 95 ns | 44 ns |
| `87/TOTALSERVICESOK` | 107 ns | 48 ns |
| `88/TOTALSERVICESWARNING` | 105 ns | 46 ns |
| `89/TOTALSERVICESCRITICAL` | 102 ns | 46 ns |
| `90/TOTALSERVICESUNKNOWN` | 108 ns | 48 ns |
| `91/TOTALSERVICESWARNINGUNHANDLED` | 101 ns | 46 ns |
| `92/TOTALSERVICESCRITICALUNHANDLED` | 104 ns | 46 ns |
| `93/TOTALSERVICESUNKNOWNUNHANDLED` | 104 ns | 44 ns |
| `94/TOTALSERVICEPROBLEMS` | 112 ns | 46 ns |
| `95/TOTALSERVICEPROBLEMSUNHANDLED` | 112 ns | 46 ns |
| `96/PROCESSSTARTTIME` | 104 ns | 36 ns |
| `97/HOSTCHECKTYPE` | 123 ns | 44 ns |
| `98/SERVICECHECKTYPE` | 124 ns | 44 ns |
| `99/LONGHOSTOUTPUT` | 181 ns | 39 ns |
| `100/LONGSERVICEOUTPUT` | 335 ns | 139 ns |
| `101/TEMPPATH` | 111 ns | 40 ns |
| `102/HOSTNOTIFICATIONNUMBER` | 204 ns | 44 ns |
| `103/SERVICENOTIFICATIONNUMBER` | 194 ns | 45 ns |
| `104/HOSTNOTIFICATIONID` | 207 ns | 43 ns |
| `105/SERVICENOTIFICATIONID` | 205 ns | 43 ns |
| `106/HOSTEVENTID` | 204 ns | 41 ns |
| `107/LASTHOSTEVENTID` | 204 ns | 41 ns |
| `108/SERVICEEVENTID` | 208 ns | 41 ns |
| `109/LASTSERVICEEVENTID` | 207 ns | 41 ns |
| `110/HOSTGROUPNAMES` | 162 ns | 85 ns |
| `111/SERVICEGROUPNAMES` | 155 ns | 89 ns |
| `116/MAXHOSTATTEMPTS` | 208 ns | 42 ns |
| `117/MAXSERVICEATTEMPTS` | 218 ns | 43 ns |
| `118/SERVICEISVOLATILE` | 213 ns | 38 ns |
| `119/TOTALHOSTSERVICES` | 140 ns | 45 ns |
| `120/TOTALHOSTSERVICESOK` | 126 ns | 41 ns |
| `121/TOTALHOSTSERVICESWARNING` | 117 ns | 41 ns |
| `122/TOTALHOSTSERVICESUNKNOWN` | 119 ns | 41 ns |
| `123/TOTALHOSTSERVICESCRITICAL` | 120 ns | 41 ns |
| `124/HOSTGROUPNOTES` | 130 ns | 42 ns |
| `125/HOSTGROUPNOTESURL` | 130 ns | 43 ns |
| `126/HOSTGROUPACTIONURL` | 132 ns | 43 ns |
| `127/SERVICEGROUPNOTES` | 127 ns | 42 ns |
| `128/SERVICEGROUPNOTESURL` | 115 ns | 42 ns |
| `129/SERVICEGROUPACTIONURL` | 110 ns | 42 ns |
| `130/HOSTGROUPMEMBERS` | 271 ns | 145 ns |
| `131/SERVICEGROUPMEMBERS` | 120 ns | 226 ns |
| `132/CONTACTGROUPNAME` | 142 ns | 46 ns |
| `133/CONTACTGROUPALIAS` | 130 ns | 45 ns |
| `134/CONTACTGROUPMEMBERS` | 124 ns | 151 ns |
| `135/CONTACTGROUPNAMES` | 162 ns | 58 ns |
| `136/NOTIFICATIONRECIPIENTS` | 130 ns | 47 ns |
| `137/NOTIFICATIONISESCALATED` | 125 ns | 38 ns |
| `138/NOTIFICATIONAUTHOR` | 146 ns | 64 ns |
| `139/NOTIFICATIONAUTHORNAME` | 116 ns | 39 ns |
| `140/NOTIFICATIONAUTHORALIAS` | 114 ns | 42 ns |
| `141/NOTIFICATIONCOMMENT` | 142 ns | 102 ns |
| `142/EVENTSTARTTIME` | 128 ns | 43 ns |
| `143/HOSTPROBLEMID` | 233 ns | 47 ns |
| `144/LASTHOSTPROBLEMID` | 236 ns | 54 ns |
| `145/SERVICEPROBLEMID` | 230 ns | 52 ns |
| `146/LASTSERVICEPROBLEMID` | 219 ns | 48 ns |
| `147/ISVALIDTIME` | 136 ns | 50 ns |
| `148/NEXTVALIDTIME` | 142 ns | 49 ns |
| `149/LASTHOSTSTATE` | 160 ns | 56 ns |
| `150/LASTHOSTSTATEID` | 232 ns | 48 ns |
| `151/LASTSERVICESTATE` | 157 ns | 50 ns |
| `152/LASTSERVICESTATEID` | 237 ns | 48 ns |
| `153/HOSTPARENTS` | 139 ns | 49 ns |
| `154/HOSTCHILDREN` | 146 ns | 44 ns |
| `155/HOSTID` | 136 ns | 47 ns |
| `156/SERVICEID` | 147 ns | 46 ns |
| `157/HOSTTIMEZONE` | 154 ns | 45 ns |
| `158/SERVICETIMEZONE` | 155 ns | 44 ns |
| `159/CONTACTTIMEZONE` | 150 ns | 51 ns |
| `160/POLLERNAME` | 191 ns | 55 ns |
| `161/POLLERID` | 183 ns | 50 ns |

</details>

### 7.3 Lecture

- **Un check complet coûte environ 0,45 µs, contre 1,7 µs avant.** C'est de
  toute façon négligeable devant le lancement de la commande (fork/exec) :
  la refonte visait la lisibilité, la performance en est un effet de bord.
- **Une macro coûte de 40 à 50 ns** ; les dates (de 160 à 270 ns) coûtent
  surtout leur mise en forme.
- **Les `$TOTAL*$` filtrées par contact ne coûtent presque plus rien** : seuls
  les objets du contact sont comptés, et leur liste est en cache. Sans
  contact, elles parcourent encore tout le poller (environ 180 µs à 11 000
  objets).
- **Les formes de groupe sont environ 6 fois plus rapides** : la valeur de
  chaque membre n'est plus mise en forme par un `std::stringstream`.

## 8. Évolution envisagée : contraindre les noms de macros

### La situation actuelle

`Engine` n'impose presque rien aux noms des macros de ressources et des macros personnalisées :

- dans le fichier de ressources, `_parse_resource_file()` (`common/engine_conf/parser.cc`) vérifie seulement que le nom commence et finit par `$` ; une ligne qui ne respecte pas ça est une erreur de configuration (`Invalid user key`). `$MY-VAR$`, `$MY.VAR$` ou `$A$B$` sont acceptés, ce dernier étant stocké sous le nom `A$B` ;
- une variable personnalisée prend comme nom la clé telle quelle, sans son `_` (`insert_customvariable()` des helpers) ;
- `process_macros()` prend comme macro tout ce qui se trouve entre un `$` et le suivant.

Cela a plusieurs conséquences :

- une macro dont le nom contient un `$` est inaccessible : `$A$B$` est lu comme la macro `A`, puis le texte `B`, puis un `$` sans `$` fermant. Seule la forme `{{$A$B$}}`, qui s'arrête sur `$}}`, la lit, par effet de bord ;
- un `:` dans le nom fonctionne pour une macro de ressources, parce que `variable_name_value()` cherche dans `users()` le texte complet, arguments compris ; il ne fonctionne pas pour une variable personnalisée, dont le nom est coupé sur le `:` ;
- comme on ne sait pas si un `$` ouvre une macro, deux mécanismes ont été ajoutés : une macro inconnue est gardée telle quelle dans la valeur d'une macro personnalisée (règle qui dépend de `custom_macro_depth`), alors qu'elle disparaît ailleurs, et la forme `{{$X$}}` permet de forcer sa suppression.

### La proposition

Imposer que le nom d'une macro de ressources ou d'une macro personnalisée respecte `[_a-zA-Z][_a-zA-Z0-9-]*`. Le `-`, déjà utilisé, reste permis.

### Ce que cela apporterait

1. **Une lecture sans ambiguïté.** Un `$` n'ouvrirait une macro que s'il est suivi d'un nom valide, puis de `:` ou du `$` fermant ; sinon, ce serait un `$` littéral. Le cas qui a motivé la règle sur les macros inconnues se réglerait de lui-même : dans `name in ('MSSQL$SIG','MSSQL$RH')`, `$SIG` est suivi de `'`, donc ce `$` est littéral, et de même pour `$RH`.
2. **Une seule règle pour les macros inconnues.** Une macro bien formée mais inconnue serait traitée de la même façon partout. `custom_macro_depth` ne servirait plus qu'à limiter la récursion.
3. **Un découpage simple.** Le `:` ne pourrait plus faire partie d'un nom : `users()` serait cherché par le nom seul, et la particularité des macros de ressources avec `:` disparaîtrait.
4. **Des erreurs au chargement.** Le parseur du fichier de ressources et les `insert_customvariable()` refuseraient un nom invalide, au lieu de stocker une macro qu'on ne pourra jamais utiliser.

### Ce que cela n'apporterait pas

- **Les arguments restent du texte libre.** Après le `:`, le premier argument est un nom d'objet (hôte, contact, groupe, timeperiod), le second une description de service, un séparateur ou un horodatage. Le `$` n'est interdit dans les noms d'objets que si `illegal_object_name_chars` le contient, et cette directive est vide par défaut (`state_helper.cc`). Le séparateur, lui, peut toujours contenir un `$`. Un texte comme `a$B:c d$` serait encore lu comme une macro.
- **Le `:` dans un nom d'objet.** Une description de service contenant un `:` passe en second argument, qui garde tout le reste de la macro. Mais un hôte ou un groupe dont le nom contient un `:` ne peut pas être désigné en premier argument.
- **L'ambiguïté de `$X:a:b$`** pour les macros de service (service `b` de l'hôte `a`, ou groupe `a` avec le séparateur `b`) reste entière.
- **La limite de récursion** reste nécessaire contre les cycles entre macros personnalisées ou entre notes.
- **`$$` et `{{$X$}}`** restent, pour la compatibilité.
- **Aucun gain de performance** : la lecture est déjà linéaire.
- **Les variables d'environnement avec un `-`** (`NAGIOS__HOSTMY-VAR`) restent illisibles par `$NAGIOS__HOSTMY-VAR` dans un script shell ; elles se lisent avec `printenv` ou depuis Perl ou Python. C'est une limite de l'export, pas une raison d'interdire le `-`.

### Avant de décider

- **Vérifier ce que Centreon Web laisse saisir** comme noms de macros personnalisées et de macros de ressources. Si des configurations existantes ont des noms hors de la regex, commencer par un avertissement au chargement, et ne passer à l'erreur qu'à une version suivante.
- **Accepter un changement de comportement** : un `$UNKNOWN$` bien formé dans la valeur d'une macro personnalisée deviendrait vide, alors qu'il est gardé aujourd'hui. Le test `MacroCustomRecursive.UnknownTokensBetweenDollarsArePreserved` et `golden.txt` changeraient.
- **Obtenir l'accord des responsables d'`Engine`** : le changement touche la syntaxe `.cfg` et `common/engine_conf/` (`docs/architecture/engine.md`, « Changes that need the owner's agreement first »). Il ferait l'objet de sa propre PR.
