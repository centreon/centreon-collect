#
# Copyright 2020 Centreon (http://www.centreon.com/)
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

package gorgone::modules::centreon::anomalydetection::tools::seasonality;

use gorgone::standard::misc;
use gorgone::class::db;
use JSON;
use POSIX ();
use Statistics::Descriptive;
use Statistics::Regression;
use strict;
use warnings;

sub new {
    my ($class, %options) = @_;
    my $self = {};
    $self->{service_id} = {};
    $self->{queries_per_transaction} = 100;
    $self->{nim_stability} = 0.001;
    $self->{parallel_workers} = defined($options{parallel_workers}) ? int($options{parallel_workers}) : 4;
    $self->{data} = {};

    bless $self, $class;
    return $self;
}

sub get_available_monitored_metrics {
    my ($self, %options) = @_;

    my ($sth, $status, $result, $anomalyServiceIdsList);

    ($status, $sth) = $options{cdb}->query({ query => 'SELECT service_id FROM mod_anomaly_service' });
    if ($status == -1) {
        return ('Query error - unable to get list of existing anomaly services', -1);
    } else {
        $result = $sth->fetchall_hashref('service_id');
        if (!defined($result)) {
            return ('Query error - unable to get available metrics', -1);
        }
        $anomalyServiceIdsList = "'" . join("','", keys %{$result}) . "'";
    }

    my $query = 'SELECT i.host_name, i.host_id, i.service_description, i.service_id, m.metric_name, m.metric_id'
        . ' FROM metrics AS m'
        . ' INNER JOIN index_data AS i ON (m.index_id = i.id)';
    if (keys %{$result} >= 1) {
        $query .= ' WHERE i.service_id NOT IN (' . $anomalyServiceIdsList . ')';
    }

    ($status, $sth) = $options{csdb}->query({ query => $query });
    if ($status == -1) {
        return ('Query error - unable to get available metrics', -1);
    } else {
        $result = $sth->fetchall_hashref('metric_id');
        if (!defined($result)) {
            return ('Query error - unable to get available metrics', -1);
        }
        return ($result, 0);
    }
}

sub get_json_values_from_rrd {
    my ($self, %options) = @_;

    my $rrdFileName = '/var/lib/centreon/metrics/' . $options{metric} . '.rrd';

    if (! -f $rrdFileName) {
        return ("File $rrdFileName doesn't exist", -1);
    }
    my $cmd = '/bin/rrdtool xport --json --showtime'
        . ' --start now' . $options{from}
        . ' --end now' . $options{to}
        . " DEF:v=$rrdFileName:value:AVERAGE"
        . " XPORT:v:'test'";
    my ($lerror, $stdout) = gorgone::standard::misc::backtick(command => $cmd, logger => $self->{logger});
    if ($lerror) {
        return ($stdout, $lerror);
    }
    my $dataJson = decode_json($stdout);

    my @data = @{$dataJson->{data}};

    my %result;
    for (my $i = 0; $i < scalar(@data); $i++) {
        $result{$data[$i][0]} = $data[$i][1];
    }

    return (\%result, 0);
}

sub normalize_data {
    my ($self, %options) = @_;

    my (@data, $timestamp);
    foreach $timestamp (keys %{$options{data}}) {
        if (defined($options{data}->{$timestamp})) {
            push (@data, $options{data}->{$timestamp})
        }
    }

    my $stat = Statistics::Descriptive::Full->new();
    $stat->add_data(@data);
    my $standard_deviation = $stat->standard_deviation();
    my $mean = $stat->mean();

    my %result;
    if (defined($standard_deviation) && (scalar $standard_deviation > 0)) {
        foreach $timestamp (keys %{$options{data}}) {
            if (defined($options{data}->{$timestamp})) {
                $result{$timestamp} = (($options{data}->{$timestamp} - $mean) / $standard_deviation);
            }
        }
    }

    return \%result;
}

sub extract_payload_data {
    my ($self, %options) = @_;

    my (@data, $timestamp);
    foreach $timestamp (keys %{$options{data}}) {
        if (defined($options{data}->{$timestamp})) {
            push (@data, $options{data}->{$timestamp})
        }
    }

    my $stat = Statistics::Descriptive::Full->new();
    $stat->add_data(@data);
    my $lowPercentile = $stat->percentile($options{low});
    my $highPercentile = $stat->percentile($options{hight});

    my %result;

    if (!defined($lowPercentile) || !defined($highPercentile)) {
        return \%result;
    }

    foreach $timestamp (keys %{$options{data}}) {
        if (
            defined($options{data}->{$timestamp})
            && $options{data}->{$timestamp} >= $lowPercentile
            && $options{data}->{$timestamp} <= $highPercentile
        ) {
            $result{$timestamp} = $options{data}->{$timestamp};
        }
    }

    return \%result;
}

sub get_mape {
    my ($self, %options) = @_;

    my ($sum, $n, $timestamp);
    $sum = 0;
    $n = 0;
    foreach $timestamp (keys %{$options{actual}}) {
        if (
            defined($options{actual}->{$timestamp})
            && defined($options{forecast}->{($timestamp - 604800)})
            && $options{actual}->{$timestamp} != 0
        ) {
            $sum += abs(($options{actual}->{$timestamp} - $options{forecast}->{($timestamp - 604800)}) / $options{actual}->{$timestamp});
            $n++;
        }
    }

    if ($n > 0) {
        return ((1/$n) * $sum);
    } else {
        return -1;
    }
}

sub get_stability {
    my ($self, %options) = @_;

    my $data = $self->extract_payload_data(
        data => $options{actual},
        low => 25,
        hight => 75
    );

    if (
        (!defined($data))
        || (keys %{$data} == 0)
        || (keys %{$data} < 2)
    ) {
        return -1;
    }

    my $reg = Statistics::Regression->new('sample regression', [ 'const', 'timestamp']);
    foreach my $timestamp (keys %{$data}) {
        $reg->include( $data->{$timestamp}, [ 1.0, $timestamp ] );
    }

    my @theta = $reg->theta();
    if (@theta) {
        return abs($theta[1]);
    } else {
        return -1;
    }
}

sub store_data {
    my ($self, %options) = @_;
    my ($message, $status, $size);

    if ($options{metric} == -1) {
        $size = keys %{$self->{data}};
        $self->{logger}->writeLogInfo(
            sprintf('[anomalydetection] -scoring- inserting %d metrics score analysis in DB', $size)
        );
        ($message, $status) = $self->insert_data();
        if ($status == -1) {
            $self->{logger}->writeLogError($message);
            return -1;
        } else {
            return 0;
        }
    } else {
        $self->{data}{$options{metric}} = {
            info => $options{info},
            mape => $options{mape},
            stability => $options{stability}
        };
    }

    if (keys %{$self->{data}} >= $self->{queries_per_transaction}) {
        $size = keys %{$self->{data}};
        $self->{logger}->writeLogInfo(
            sprintf('[anomalydetection] -scoring- inserting %d metrics score analysis in DB', $size)
        );
        ($message, $status) = $self->insert_data();
        if ($status == -1) {
            $self->{logger}->writeLogError($message);
            return -1;
        }
    }

    return 0;
}

sub insert_data {
    my ($self, %options) = @_;

    my $query = 'INSERT INTO `mod_anomaly_service_score_analysis`(metric_id, metric_name, host_name, host_id,'
        . ' service_description, service_id, mape, stability) VALUES(?, ?, ?, ?, ?, ?, ?, ?)'
        . ' ON DUPLICATE KEY UPDATE metric_name = ?, host_name = ?, host_id = ?, service_description = ?, service_id = ?,'
        . ' mape = ?, stability = ?';

    return ('Cannot start transaction', -1) if ($self->{cdb}->start_transaction() == -1);

    eval {
        my $sth = $self->{cdb}->prepare($query);
        my @score_rows;

        foreach my $metricId (keys %{$self->{data}}) {
            push @score_rows, [
                int($metricId),
                $self->{data}{$metricId}->{info}->{metric_name},
                $self->{data}{$metricId}->{info}->{host_name}, $self->{data}{$metricId}->{info}->{host_id},
                $self->{data}{$metricId}->{info}->{service_description}, $self->{data}{$metricId}->{info}->{service_id},
                $self->{data}{$metricId}->{mape}, $self->{data}{$metricId}->{stability},
                $self->{data}{$metricId}->{info}->{metric_name},
                $self->{data}{$metricId}->{info}->{host_name}, $self->{data}{$metricId}->{info}->{host_id},
                $self->{data}{$metricId}->{info}->{service_description}, $self->{data}{$metricId}->{info}->{service_id},
                $self->{data}{$metricId}->{mape}, $self->{data}{$metricId}->{stability}
            ];
        }

        my @tuple_status;
        $sth->execute_for_fetch(sub { shift @score_rows }, \@tuple_status);
        die "commit failed\n" if ($self->{cdb}->commit() == -1);
        $self->{data} = {};
    };

    if ($@) {
        my $error = $@;
        # rollback() is a no-op when db::error() already closed the transaction
        $self->{cdb}->rollback() if ($self->{cdb}->{in_transaction});
        return ($error, -1);
    }

    return ('', 0);
}

sub calculate_star_score {
    my ($self, %options) = @_;

    # First check there is data eligible for scoring
    my ($status, $sth) = $self->{cdb}->query({
        query => 'SELECT COUNT(*) AS cnt'
            . ' FROM mod_anomaly_service_score_analysis'
            . ' WHERE mape != -1 AND stability != -1 AND stability <= ' . $self->{nim_stability}
    });
    if ($status == -1) {
        $self->{logger}->writeLogError('[anomalydetection] -scoring- query error - unable to count eligible metrics');
        return -1;
    }
    my $row = $sth->fetchrow_hashref();
    if (!defined($row) || $row->{cnt} == 0) {
        $self->{logger}->writeLogError('[anomalydetection] -scoring- no data match minimum stability');
        return -1;
    }

    # Single UPDATE using NTILE(5) window function:
    #   score = |z(mape)| * |z(stability)|, lower score = better fit = more stars
    #   NTILE(5) ORDER BY score ASC → bucket 1 = best 20% → 6-1 = 5 stars
    ($status) = $self->{cdb}->query({
        query => 'UPDATE mod_anomaly_service_score_analysis t'
            . ' INNER JOIN ('
            . '   SELECT metric_id,'
            . '     6 - NTILE(5) OVER (ORDER BY score) AS star_score'
            . '   FROM ('
            . '     SELECT metric_id,'
            . '       ABS((mape      - s.avg_mape)      / NULLIF(s.std_mape,      0))'
            . '     * ABS((stability - s.avg_stability) / NULLIF(s.std_stability, 0)) AS score'
            . '     FROM mod_anomaly_service_score_analysis'
            . '     CROSS JOIN ('
            . '       SELECT AVG(mape)      AS avg_mape,      STD(mape)      AS std_mape,'
            . '              AVG(stability) AS avg_stability,  STD(stability) AS std_stability'
            . '       FROM mod_anomaly_service_score_analysis'
            . '       WHERE mape != -1 AND stability != -1'
            . '     ) s'
            . '     WHERE mape != -1 AND stability != -1 AND stability <= ' . $self->{nim_stability}
            . '   ) scored'
            . ' ) stars ON t.metric_id = stars.metric_id'
            . ' SET t.star_score = stars.star_score'
    });
    if ($status == -1) {
        $self->{logger}->writeLogError('[anomalydetection] -scoring- query error - unable to update star scores');
        return -1;
    }

    return 0;
}

sub process_metrics_chunk {
    my ($self, $chunk, $metricsList) = @_;

    $self->{data} = {};

    my ($actual, $forecast, $mape, $stability, $status);
    foreach my $metric (@{$chunk}) {
        ($actual, $status) = $self->get_json_values_from_rrd(metric => $metric, from => '-2w', to => '');
        next if $status == -1;

        ($forecast, $status) = $self->get_json_values_from_rrd(metric => $metric, from => '-4w', to => '-2w');
        next if $status == -1;

        $actual   = $self->normalize_data(data => $actual);
        $forecast = $self->normalize_data(data => $forecast);
        $mape      = $self->get_mape(actual => $actual, forecast => $forecast);
        $stability = $self->get_stability(actual => $actual);

        $status = $self->store_data(
            metric    => $metric,
            info      => $metricsList->{$metric},
            mape      => $mape,
            stability => $stability
        );
        return -1 if $status == -1;
    }

    return $self->store_data(metric => -1);
}

sub run {
    my $self = shift;
    my ($logger, $centreon_db, $centstorage_db) = @_;

    $self->{logger} = $logger;
    $self->{cdb}    = $centreon_db;

    $self->{logger}->writeLogInfo('[anomalydetection] -scoring- start score analysis');

    my ($metricsList, $status) = $self->get_available_monitored_metrics(
        cdb  => $centreon_db,
        csdb => $centstorage_db
    );
    if ($status == -1) {
        $self->{logger}->writeLogError($metricsList);
        return -1;
    }

    my @metric_ids = keys %{$metricsList};
    my $total      = scalar(@metric_ids);

    if ($total > 0) {
        my $workers    = ($total < $self->{parallel_workers}) ? $total : $self->{parallel_workers};
        my $chunk_size = int($total / $workers);

        $self->{logger}->writeLogInfo(sprintf(
            '[anomalydetection] -scoring- processing %d metrics with %d workers',
            $total, $workers
        ));

        # Slice metric IDs into equal chunks (last chunk absorbs remainder)
        my @chunks;
        for my $i (0 .. $workers - 1) {
            my $start = $i * $chunk_size;
            my $end   = ($i == $workers - 1) ? $total - 1 : $start + $chunk_size - 1;
            push @chunks, [@metric_ids[$start .. $end]];
        }

        my @pids;
        for my $chunk (@chunks) {
            my $pid = fork();
            if (!defined($pid)) {
                $self->{logger}->writeLogError("[anomalydetection] -scoring- fork failed: $!");
                # Fallback: run this chunk inline in the parent
                $self->process_metrics_chunk($chunk, $metricsList);
                next;
            }

            if ($pid == 0) {
                # Prevent DBI from closing the parent's connection when this child exits.
                # The centstorage connection is not used by workers (they only read RRD files).
                $centreon_db->set_inactive_destroy() if defined $centreon_db->{instance};

                # Each worker needs its own DB connection
                $self->{cdb} = gorgone::class::db->new(
                    dsn      => $centreon_db->{dsn},
                    user     => $centreon_db->{user},
                    password => $centreon_db->{password},
                    force    => 2,
                    logger   => $self->{logger}
                );

                my $ret = -1;
                eval { $ret = $self->process_metrics_chunk($chunk, $metricsList); };
                if ($@) {
                    $self->{logger}->writeLogError("[anomalydetection] -scoring- worker $$ died: $@");
                    $ret = -1;
                }

                # _exit() skips END blocks and destructors inherited from the gorgone process
                # (ZMQ context, DBI handles, ...) which are not safe to run in a forked child
                POSIX::_exit($ret == 0 ? 0 : 1);
            }

            push @pids, $pid;
        }

        # Wait for all workers and collect exit codes
        my $failures = 0;
        for my $pid (@pids) {
            my $ret = waitpid($pid, 0);
            next if ($ret != $pid || $? == 0);

            $failures++;
            $self->{logger}->writeLogError(sprintf(
                '[anomalydetection] -scoring- worker %d failed (exit code: %d, signal: %d)',
                $pid, $? >> 8, $? & 127
            ));
        }

        if ($failures > 0) {
            $self->{logger}->writeLogError(
                "[anomalydetection] -scoring- $failures worker(s) failed during metric processing"
            );
            return -1;
        }
    }

    $self->{logger}->writeLogInfo('[anomalydetection] -scoring- define stars score');
    $status = $self->calculate_star_score();
    return -1 if $status == -1;

    $self->{logger}->writeLogInfo('[anomalydetection] -scoring- end of score analysis');

    return 0;
}

1;
