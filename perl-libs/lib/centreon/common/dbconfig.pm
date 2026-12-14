#
# Copyright 2026 Centreon (http://www.centreon.com/)
#
# Centreon is a full-fledged industry-strength solution that meets
# the needs in IT infrastructure and application monitoring for
# service performance.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#

package centreon::common::dbconfig;

# Connection settings of the Centreon databases, read from the file Gorgone reads them from
# (/etc/centreon/config.d/10-database.yaml), so that all the Centreon Perl tools connect with the same
# configuration, TLS options of the DSN included:
#
#   database:
#     db_configuration:
#       dsn: "mysql:host=127.0.0.1:port=3306;dbname=centreon;mysql_ssl=1;..."
#       username: "centreon"
#       password: "secret"
#     db_realtime:
#       dsn: "mysql:host=127.0.0.1:port=3306;dbname=centreon_storage;..."
#       username: "centreon"
#       password: "secret"
#
# Values can be paths of secrets stored in the vault (secret::hashicorp_vault::...), as for Gorgone.

use strict;
use warnings;
use YAML::XS;
use centreon::common::logger;
use centreon::common::centreonvault;

use constant {
    DEFAULT_CONFIG_FILE => '/etc/centreon/config.d/10-database.yaml',
    DEFAULT_VAULT_FILE  => '/var/lib/centreon/vault/vault.json'
};

# Name of a database, as used by the Centreon Perl tools (centreon_db and centstorage_db in conf.pm),
# and its section in the configuration file.
my %SECTIONS = (
    centreon    => 'db_configuration',
    centstorage => 'db_realtime'
);

# Read the configuration file.
# - file: configuration file (default /etc/centreon/config.d/10-database.yaml)
# - vault_file: configuration file of the vault (default /var/lib/centreon/vault/vault.json)
# - logger: logger used by the vault
# Returns (0, undef) if the file does not exist or is empty, so that the caller can use another source,
# (0, { centreon => { dsn, username, password }, centstorage => { dsn, username, password } }),
# or (-1, error message) if the file cannot be read or is not valid.
sub load {
    my (%options) = @_;

    my $file = defined($options{file}) ? $options{file} : DEFAULT_CONFIG_FILE;
    return (0, undef) if (!-e $file || -z $file);

    my $yaml = eval { YAML::XS::LoadFile($file) };
    return (-1, "cannot read the database configuration file '$file': " . ($@ ne '' ? $@ : $!)) if (!defined($yaml));
    $yaml = $yaml->{database} if (ref($yaml) eq 'HASH');
    return (-1, "no 'database' section in the database configuration file '$file'") if (ref($yaml) ne 'HASH');

    my $vault;
    my %config;
    foreach my $name (sort keys %SECTIONS) {
        my $section = $yaml->{ $SECTIONS{$name} };
        if (ref($section) ne 'HASH' || !defined($section->{dsn}) || $section->{dsn} eq '' || !defined($section->{username})) {
            return (-1, "no dsn and username for '$SECTIONS{$name}' in the database configuration file '$file'");
        }

        foreach my $key ('dsn', 'username', 'password') {
            my $value = $section->{$key};
            if (defined($value) && $value =~ /^secret::hashicorp_vault::/) {
                # the vault is only used, and its absence only reported, when a value is stored in it
                $vault = centreon::common::centreonvault->new(
                    logger => defined($options{logger}) ? $options{logger} : centreon::common::logger->new(),
                    config_file => defined($options{vault_file}) ? $options{vault_file} : DEFAULT_VAULT_FILE
                ) if (!defined($vault));
                $value = $vault->get_secret($value);
            }
            $config{$name}->{$key} = $value;
        }
    }

    return (0, \%config);
}

# Options of centreon::common::db to connect to a database.
# - database: 'centreon' (configuration database) or 'centstorage' (real-time database)
# - config: configuration returned by load(). If it is not defined, the options come from the legacy
#   configuration file of the tools (conf.pm) given in centreon_config
# - centreon_config: content of conf.pm
sub db_options {
    my (%options) = @_;

    if (defined($options{config})) {
        my $config = $options{config}->{ $options{database} };
        return (dsn => $config->{dsn}, user => $config->{username}, password => $config->{password});
    }

    my $legacy = $options{centreon_config};
    return (
        db => $legacy->{ $options{database} . '_db' },
        host => $legacy->{db_host},
        port => $legacy->{db_port},
        user => $legacy->{db_user},
        password => $legacy->{db_passwd}
    );
}

1;
