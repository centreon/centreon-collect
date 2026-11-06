-- Database user of gorgone in the TLS robot tests: REQUIRE SSL makes a clear connection fail.
CREATE USER 'centreon_tls'@'%' IDENTIFIED BY 'password' REQUIRE SSL;
GRANT ALL PRIVILEGES ON `centreon`.* TO 'centreon_tls'@'%';
GRANT ALL PRIVILEGES ON `centreon-storage`.* TO 'centreon_tls'@'%';
GRANT ALL PRIVILEGES ON `centreon-remote`.* TO 'centreon_tls'@'%';
