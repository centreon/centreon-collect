#!/usr/bin/perl

use strict;
use warnings;
use Test2::V0;
use File::Temp qw(tempfile);
use FindBin;
use lib "$FindBin::Bin/../../";
use centreon::common::misc;
use centreon::common::db;

package FakeLogger {
    sub new { return bless { infos => [], errors => [] }, shift; }
    sub writeLogInfo { my ($self, $message) = @_; push @{ $self->{infos} }, $message; }
    sub writeLogError { my ($self, $message) = @_; push @{ $self->{errors} }, $message; }
}

sub write_file {
    my ($suffix, $content) = @_;
    my ($fh, $filename) = tempfile(SUFFIX => $suffix, UNLINK => 1);
    print $fh $content;
    close($fh);
    return $filename;
}

sub yaml_config {
    my ($dsn_suffix) = @_;
    return write_file('.yaml', <<"YAML");
database:
  db_configuration:
    dsn: "mysql:host=db;dbname=centreon$dsn_suffix"
    username: "u"
    password: "p"
  db_realtime:
    dsn: "mysql:host=db;dbname=centreon_storage$dsn_suffix"
    username: "u"
    password: "p"
YAML
}

my $conf_pm = write_file('.pm', <<'PM');
$centreon::common::misc::centreon_config = { centreon_db => 'centreon', centstorage_db => 'centreon_storage', db_host => 'newhost', db_port => 3306, db_user => 'u', db_passwd => 'p' };
1;
PM

sub with_database_config_file {
    my $logger = FakeLogger->new();
    my $cdb = centreon::common::db->new(dsn => 'mysql:host=db;dbname=centreon;mysql_ssl=1', user => 'u', password => 'p', logger => $logger);
    my $csdb = centreon::common::db->new(dsn => 'mysql:host=db;dbname=centreon_storage;mysql_ssl=1', user => 'u', password => 'p', logger => $logger);

    my $file = write_file('.yaml', '');
    $file = yaml_config(';mysql_ssl=1');
    is([centreon::common::misc::reload_db_config($logger, $conf_pm, $cdb, $csdb, database_config_file => $file)], [0, 0, 0],
        'nothing to reconnect when the database configuration has not changed');

    $file = yaml_config(';mysql_ssl=1;mysql_ssl_ca_file=/ca.pem');
    is([centreon::common::misc::reload_db_config($logger, $conf_pm, $cdb, $csdb, database_config_file => $file)], [0, 1, 1],
        'both connections are to be reconnected when the DSN has changed');
    is($cdb->dsn(), 'mysql:host=db;dbname=centreon;mysql_ssl=1;mysql_ssl_ca_file=/ca.pem', 'the DSN of the configuration database is updated');
    is($csdb->dsn(), 'mysql:host=db;dbname=centreon_storage;mysql_ssl=1;mysql_ssl_ca_file=/ca.pem', 'the DSN of the real-time database is updated');

    is([centreon::common::misc::reload_db_config($logger, $conf_pm, undef, $csdb, database_config_file => $file)], [0, 0, 0],
        'a single connection can be given');

    my $invalid = write_file('.yaml', "database: [\n");
    is([centreon::common::misc::reload_db_config($logger, $conf_pm, $cdb, $csdb, database_config_file => $invalid)], [-1],
        'an invalid database configuration file is an error');
}

sub without_database_config_file {
    my $logger = FakeLogger->new();
    my $cdb = centreon::common::db->new(db => 'centreon', host => 'db', port => 3306, user => 'u', password => 'p', logger => $logger);
    is([centreon::common::misc::reload_db_config($logger, $conf_pm, $cdb, undef, database_config_file => '/this/file/does/not/exist.yaml')], [0, 1, 0],
        'conf.pm is used where there is no database configuration file');
    is($cdb->host(), 'newhost', 'the host of conf.pm is applied');
}

with_database_config_file();
without_database_config_file();
done_testing();
