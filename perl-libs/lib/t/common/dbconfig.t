#!/usr/bin/perl

use strict;
use warnings;
use Test2::V0;
use Test2::Plugin::NoWarnings echo => 1;
use File::Temp;
use FindBin;
use lib "$FindBin::Bin/../../";
use centreon::common::dbconfig;

sub config_file {
    my ($content) = @_;
    my $file = File::Temp->new(SUFFIX => '.yaml');
    print {$file} $content;
    $file->flush();
    return $file;
}

my $valid = <<'EOF';
database:
  db_configuration:
    dsn: "mysql:host=127.0.0.1:port=3306;dbname=centreon;mysql_ssl=1;mysql_ssl_ca_file=/etc/ca.pem;mysql_ssl_verify_server_cert=1"
    username: "centreon"
    password: "pass;word"
  db_realtime:
    dsn: "mysql:host=127.0.0.1:port=3306;dbname=centreon_storage"
    username: "centreon_storage"
    password: ""
EOF

sub file_without_content {
    is([centreon::common::dbconfig::load(file => '/this/file/does/not/exist.yaml')], [0, undef], 'no file: nothing to load');
    my $file = config_file('');
    is([centreon::common::dbconfig::load(file => $file->filename)], [0, undef], 'empty file: nothing to load');
}

sub valid_file {
    my $file = config_file($valid);
    my ($status, $config) = centreon::common::dbconfig::load(file => $file->filename);
    is($status, 0, 'valid file');
    is($config, {
        centreon => {
            dsn => 'mysql:host=127.0.0.1:port=3306;dbname=centreon;mysql_ssl=1;mysql_ssl_ca_file=/etc/ca.pem;mysql_ssl_verify_server_cert=1',
            username => 'centreon',
            password => 'pass;word'
        },
        centstorage => { dsn => 'mysql:host=127.0.0.1:port=3306;dbname=centreon_storage', username => 'centreon_storage', password => '' }
    }, 'the DSN, with its TLS options, the user and the password of each database');

    is({centreon::common::dbconfig::db_options(config => $config, database => 'centreon')},
        { dsn => $config->{centreon}->{dsn}, user => 'centreon', password => 'pass;word' }, 'options for the configuration database');
    is({centreon::common::dbconfig::db_options(config => $config, database => 'centstorage')},
        { dsn => $config->{centstorage}->{dsn}, user => 'centreon_storage', password => '' }, 'options for the real-time database');
}

sub invalid_files {
    my $file = config_file("database: [\n");
    my ($status, $error) = centreon::common::dbconfig::load(file => $file->filename);
    is($status, -1, 'invalid YAML is refused');
    like($error, qr/cannot read the database configuration file/, 'invalid YAML error');

    $file = config_file("something: else\n");
    ($status, $error) = centreon::common::dbconfig::load(file => $file->filename);
    is($status, -1, 'file without database section is refused');
    like($error, qr/no 'database' section/, 'no database section error');

    $file = config_file("database:\n  db_configuration:\n    dsn: 'mysql:dbname=centreon'\n    username: centreon\n");
    ($status, $error) = centreon::common::dbconfig::load(file => $file->filename);
    is($status, -1, 'a database section is missing');
    like($error, qr/no dsn and username for 'db_realtime'/, 'missing section error');

    $file = config_file($valid);
    chmod(0000, $file->filename);
    SKIP: {
        skip 'root can read any file', 2 if ($> == 0);
        ($status, $error) = centreon::common::dbconfig::load(file => $file->filename);
        is($status, -1, 'unreadable file is refused, there is no silent fallback');
        like($error, qr/cannot read the database configuration file/, 'unreadable file error');
    }
}

sub vault_secrets {
    my @requests;
    my $mock = mock 'centreon::common::centreonvault' => (
        override => [
            new => sub { my ($class, %options) = @_; push @requests, "vault:$options{config_file}"; return bless {}, $class; },
            get_secret => sub { my ($self, $secret) = @_; push @requests, $secret; return "resolved($secret)"; }
        ]
    );

    my $file = config_file($valid);
    centreon::common::dbconfig::load(file => $file->filename);
    is(\@requests, [], 'the vault is not used when no value is stored in it');

    $file = config_file(<<'EOF');
database:
  db_configuration:
    dsn: "mysql:dbname=centreon"
    username: "secret::hashicorp_vault::centreon/db::user"
    password: "secret::hashicorp_vault::centreon/db::password"
  db_realtime:
    dsn: "mysql:dbname=centreon_storage"
    username: "centreon"
    password: "plain"
EOF
    my ($status, $config) = centreon::common::dbconfig::load(file => $file->filename, vault_file => '/tmp/vault.json');
    is($status, 0, 'vault secrets');
    is($config->{centreon}->{username}, 'resolved(secret::hashicorp_vault::centreon/db::user)', 'user read from the vault');
    is($config->{centreon}->{password}, 'resolved(secret::hashicorp_vault::centreon/db::password)', 'password read from the vault');
    is($config->{centstorage}->{password}, 'plain', 'other values are not changed');
    is(\@requests, ['vault:/tmp/vault.json', 'secret::hashicorp_vault::centreon/db::user', 'secret::hashicorp_vault::centreon/db::password'],
        'one vault object, used for the secrets only');
}

sub legacy_options {
    my $conf = { centreon_db => 'centreon', centstorage_db => 'centreon_storage', db_host => 'db', db_port => 3307, db_user => 'u', db_passwd => 'p' };
    is({centreon::common::dbconfig::db_options(centreon_config => $conf, database => 'centreon')},
        { db => 'centreon', host => 'db', port => 3307, user => 'u', password => 'p' }, 'conf.pm options for the configuration database');
    is({centreon::common::dbconfig::db_options(centreon_config => $conf, database => 'centstorage')},
        { db => 'centreon_storage', host => 'db', port => 3307, user => 'u', password => 'p' }, 'conf.pm options for the real-time database');
}

file_without_content();
valid_file();
invalid_files();
vault_secrets();
legacy_options();
done_testing();
