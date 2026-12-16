################################################################################
# Copyright 2005-2013 Centreon
# Centreon is developped by : Julien Mathis and Romain Le Merlus under
# GPL Licence 2.0.
# 
# This program is free software; you can redistribute it and/or modify it under 
# the terms of the GNU General Public License as published by the Free Software 
# Foundation ; either version 2 of the License.
# 
# This program is distributed in the hope that it will be useful, but WITHOUT ANY
# WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A 
# PARTICULAR PURPOSE. See the GNU General Public License for more details.
# 
# You should have received a copy of the GNU General Public License along with 
# this program; if not, see <http://www.gnu.org/licenses>.
# 
# Linking this program statically or dynamically with other modules is making a 
# combined work based on this program. Thus, the terms and conditions of the GNU 
# General Public License cover the whole combination.
# 
# As a special exception, the copyright holders of this program give Centreon 
# permission to link this program with independent modules to produce an executable, 
# regardless of the license terms of these independent modules, and to copy and 
# distribute the resulting executable under terms of Centreon choice, provided that 
# Centreon also meet, for each linked independent module, the terms  and conditions 
# of the license of that module. An independent module is a module which is not 
# derived from this program. If you modify this program, you may extend this 
# exception to your version of the program, but you are not obliged to do so. If you
# do not wish to do so, delete this exception statement from your version.
# 
#
####################################################################################

package centreon::script;

use strict;
use warnings;
use FindBin;
use Getopt::Long;
use Pod::Usage;
use centreon::common::logger;
use centreon::common::db;
use centreon::common::dbconfig;
use centreon::common::lock;

use vars qw($centreon_config);
use vars qw($mysql_user $mysql_passwd $mysql_host $mysql_database_oreon $mysql_database_ods $mysql_database_ndo $instance_mode);

$SIG{__DIE__} = sub {
    return unless defined $^S and $^S == 0; # Ignore errors in eval
    my $error = shift;
    print "Error: $error";
    exit 1;
};

sub new {
    my ($class, $name, %options) = @_;
    my %defaults = 
      (
       config_file => "/etc/centreon/conf.pm",
       database_config_file => undef,
       log_file => undef,
       centreon_db_conn => 0,
       centstorage_db_conn => 0,
       severity => "info",
       noconfig => 0,
       requireconfig => 0,
       noconfig_skip => 0,
       noroot => 0,
       instance_mode => "central"
      );
    my $self = {%defaults, %options};

    bless $self, $class;
    $self->{name} = $name;
    $self->{logger} = centreon::common::logger->new();
    $self->{options} = {
        "config=s" => \$self->{config_file},
        "logfile=s" => \$self->{log_file},
        "severity=s" => \$self->{severity},
        "help|?" => \$self->{help}
    };
    return $self;
}

sub init {
    my $self = shift;

    if (defined $self->{log_file}) {
        $self->{logger}->file_mode($self->{log_file});
    }
    $self->{logger}->severity($self->{severity});

    if ($self->{noroot} == 1) {
        # Stop exec if root
        if ($< == 0) {
            $self->{logger}->writeLogError("Can't execute script as root.");
            die("Quit");
        }
    }
    
    if ($self->{centreon_db_conn}) {
        $self->{cdb} = centreon::common::db->new
          ($self->db_options('centreon'),
           logger => $self->{logger});
        $self->{lock} = centreon::common::lock::sql->new($self->{name}, dbc => $self->{cdb});
        $self->{lock}->set();
    }
    if ($self->{centstorage_db_conn}) {
        $self->{csdb} = centreon::common::db->new
          ($self->db_options('centstorage'),
           logger => $self->{logger});
    }
    $self->{instance_mode} = $instance_mode;
}

# Options of centreon::common::db to connect to the 'centreon' (configuration) or 'centstorage' (real-time) database.
# They come from the file Gorgone reads its database configuration from, /etc/centreon/config.d/10-database.yaml
# (database_config_file), so that all the tools connect with the same configuration, and from the legacy
# configuration file of the tools (conf.pm) where there is no such file.
sub db_options {
    my ($self, $database) = @_;

    if (!$self->{database_config_loaded}) {
        my ($status, $config) = centreon::common::dbconfig::load(
            file => $self->{database_config_file},
            logger => $self->{logger}
        );
        if ($status == -1) {
            $self->{logger}->writeLogError($config);
            die("Quit");
        }
        $self->{database_config} = $config;
        $self->{database_config_loaded} = 1;
    }

    return centreon::common::dbconfig::db_options(
        config => $self->{database_config},
        centreon_config => $self->{centreon_config},
        database => $database
    );
}

sub DESTROY {
    my $self = shift;

    if (defined $self->{cdb}) {
        $self->{cdb}->disconnect();
    }
    if (defined $self->{csdb}) {
        $self->{csdb}->disconnect();
    }
}

sub add_options {
    my ($self, %options) = @_;

    $self->{options} = {%{$self->{options}}, %options};
}

sub parse_options {
    my $self = shift;

    Getopt::Long::Configure('bundling');
    die "Command line error" if !GetOptions(%{$self->{options}});
    pod2usage(-exitval => 1, -input => $FindBin::Bin . "/" . $FindBin::Script) if $self->{help};
    if ($self->{noconfig} == 0) {
        if (-e "$self->{config_file}" && -s "$self->{config_file}") {
            require $self->{config_file};
            $self->{centreon_config} = $centreon_config;
        } elsif ($self->{requireconfig} == 1) {
            # The configuration file is required but not available yet (e.g. right
            # after installation, before the first configuration export). There is
            # nothing to do, so flag it to skip execution instead of failing while
            # connecting to the database and polluting the logs with errors.
            # The logger severity is normally applied in init(), which we skip in
            # this case, so apply it here to make sure this message is emitted.
            $self->{logger}->severity($self->{severity});
            $self->{logger}->writeLogInfo("Configuration file $self->{config_file} does not exist or is empty yet, nothing to do.");
            $self->{noconfig_skip} = 1;
        }
    }
}

sub run {
    my $self = shift;

    $self->parse_options();
    # A required configuration file is not available yet: nothing to do, exit
    # quietly (parse_options already logged the reason) before touching the
    # database. This also stops subclasses, which call SUPER::run() first.
    exit(0) if $self->{noconfig_skip};
    $self->init();
}

1;
