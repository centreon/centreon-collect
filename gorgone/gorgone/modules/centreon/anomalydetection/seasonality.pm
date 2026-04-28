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

package gorgone::modules::centreon::anomalydetection::seasonality;

use gorgone::standard::misc;
use JSON;
use Statistics::Descriptive;
use Statistics::Regression;
use strict;
use warnings;

sub new {
    my $class = shift;
    my $self = {};
    $self->{service_id} = {};
    $self->{queries_per_transaction} = 100;
    $self->{nim_stability} = 0.001;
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
            sprintf('[anomalydetection] -seasonality- inserting %d metrics score analysis in DB', $size)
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
            sprintf('[anomalydetection] -seasonality- inserting %d metrics score analysis in DB', $size)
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

    $self->{cdb}->{instance}->{AutoCommit} = 0;

    eval {
        my $sth = $self->{cdb}->{instance}->prepare($query);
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
        $self->{cdb}->{instance}->commit();
        $self->{data} = {};
    };

    if ($@) {
        $self->{cdb}->{instance}->rollback();
        $self->{cdb}->{instance}->{AutoCommit} = 1;
        return ($@, -1);
    }
    $self->{cdb}->{instance}->{AutoCommit} = 1;

    return ('', 0);
}

sub calculate_star_score {
    my ($self, %options) = @_;

    my ($sth, $status, @data, %starsResult, $score);

    ($status, $sth) = $self->{cdb}->query({
        query => "SELECT AVG(mape) AS avg_mape, STD(mape) AS std_mape,"
            . " AVG(stability) AS avg_stability, STD(stability) AS std_stability"
            . " FROM mod_anomaly_service_score_analysis"
            . " WHERE mape != '-1' AND stability != '-1'"
    });
    if ($status == -1) {
        $self->{logger}->writeLogError('[anomalydetection] -seasonality- query error - unable to get score data');
        return -1;
    }
    my $row = $sth->fetchrow_hashref();
    my ($avg_mape, $std_mape, $avg_stability, $std_stability);
    $avg_mape = $row->{avg_mape};
    $std_mape = $row->{std_mape};
    $avg_stability = $row->{avg_stability};
    $std_stability = $row->{std_stability};

    ($status, $sth) = $self->{cdb}->query({
        query => "SELECT metric_id, mape, stability"
            . " FROM mod_anomaly_service_score_analysis"
            . " WHERE mape != '-1' AND stability != '-1'"
    });
    if ($status == -1) {
        $self->{logger}->writeLogError('[anomalydetection] -seasonality- query error - unable to get score data');
        return -1;
    }

    my $ref_result = $sth->fetchall_hashref('metric_id');
    my ($nomalized_mape_data, $normalized_stability_data);
    foreach (keys %$ref_result) {
        if ($ref_result->{$_}->{stability} <= $self->{nim_stability}) {
            $nomalized_mape_data = abs(($ref_result->{$_}->{mape} - $avg_mape) / $std_mape);
            $normalized_stability_data = abs(($ref_result->{$_}->{stability} - $avg_stability) / $std_stability);
            push (@data, ($nomalized_mape_data * $normalized_stability_data));
        }
    }

    if (!@data || scalar(@data) <= 0) {
        $self->{logger}->writeLogError('[anomalydetection] -seasonality- no data match minimum stability');
        return -1;
    }

    my $stat = Statistics::Descriptive::Full->new();
    $stat->add_data(@data);
    my $level1 = $stat->percentile(20);
    my $level2 = $stat->percentile(40);
    my $level3 = $stat->percentile(60);
    my $level4 = $stat->percentile(80);

    foreach (keys %$ref_result) {
        $nomalized_mape_data = abs(($ref_result->{$_}->{mape} - $avg_mape) / $std_mape);
        $normalized_stability_data = abs(($ref_result->{$_}->{stability} - $avg_stability) / $std_stability);
        $score = ($nomalized_mape_data * $normalized_stability_data);
        if ($ref_result->{$_}->{stability} <= $self->{nim_stability}) {
            if ($score < $level1) {
                $starsResult{$_} = 5;
            } elsif ($score < $level2) {
                $starsResult{$_} = 4;
            } elsif ($score < $level3) {
                $starsResult{$_} = 3;
            } elsif ($score < $level4) {
                $starsResult{$_} = 2;
            } else {
                $starsResult{$_} = 1;
            }
        }
    }

    my $update_query = 'UPDATE `mod_anomaly_service_score_analysis` SET star_score = ? WHERE metric_id = ?';
    $self->{cdb}->{instance}->{AutoCommit} = 0;

    eval {
        my $sth = $self->{cdb}->{instance}->prepare($update_query);
        my (@score_rows, @tuple_status);

        foreach my $metricId (keys %starsResult) {
            push @score_rows, [
                int($starsResult{$metricId}),
                int($metricId)
            ];

            if (scalar(@score_rows) >= $self->{queries_per_transaction}) {
                $sth->execute_for_fetch(sub { shift @score_rows }, \@tuple_status);
                $self->{cdb}->{instance}->commit();

                if ($@) {
                    $self->{cdb}->{instance}->rollback();
                    $self->{logger}->writeLogError("[anomalydetection] -seasonality- query error: $@");
                    last;
                }

                @score_rows = ();
            }
        }

        if (scalar(@score_rows) > 0) {
            $sth->execute_for_fetch(sub { shift @score_rows }, \@tuple_status);
            $self->{cdb}->{instance}->commit();

            if ($@) {
                $self->{cdb}->{instance}->rollback();
                $self->{logger}->writeLogError("[anomalydetection] -seasonality- query error: $@");
            }
        }
    };

    if ($@) {
        $self->{cdb}->{instance}->rollback();
    }
    $self->{cdb}->{instance}->{AutoCommit} = 1;

    return 0;
}

sub run {
    my $self = shift;
    my ($logger, $centreon_db, $centstorage_db) = @_;

    $self->{logger} = $logger;
    $self->{cdb} = $centreon_db;
    $self->{csdb} = $centstorage_db;

    $self->{logger}->writeLogInfo('[anomalydetection] -seasonality- start score analysis');

    my ($metricsList, $status) = $self->get_available_monitored_metrics(
        cdb => $centreon_db,
        csdb => $centstorage_db
    );
    if ($status == -1) {
        $self->{logger}->writeLogError($metricsList);
        return -1;
    }

    my ($actual, $forecast, $mape, $stability);
    foreach my $metric (keys %{$metricsList}) {
        ($actual, $status) = $self->get_json_values_from_rrd(
            metric => $metric,
            from => '-2w',
            to => ''
        );
        if ($status == -1) {
            next;
        }
        ($forecast, $status) = $self->get_json_values_from_rrd(
            metric => $metric,
            from => '-4w',
            to => '-2w'
        );
        if ($status == -1) {
            next;
        }

        $actual = $self->normalize_data(data => $actual);
        $forecast = $self->normalize_data(data => $forecast);

        $mape = $self->get_mape(actual => $actual, forecast => $forecast);
        $stability = $self->get_stability(actual => $actual);

        $status = $self->store_data(
            metric => $metric,
            info => $metricsList->{$metric},
            mape => $mape,
            stability => $stability
        );
        if ($status == -1) {
            return -1;
        }
    }

    $status = $self->store_data(metric => -1);
    return -1 if ($status == -1);

    $self->{logger}->writeLogInfo('[anomalydetection] -seasonality- define stars score');
    $status = $self->calculate_star_score();
    return -1 if ($status == -1);

    $self->{logger}->writeLogInfo('[anomalydetection] -seasonality- end of score analysis');

    return 0;
}

1;
