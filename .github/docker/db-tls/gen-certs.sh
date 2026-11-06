#!/bin/sh
# Test certificates for the database TLS of the gorgone robot tests: a CA, and a server certificate for the
# mariadb service. The service then stays up, so that docker compose --exit-code-from keeps running.
set -e

dir=/db-tls
if [ ! -f "$dir/server.pem" ]; then
    cd "$dir"
    openssl req -x509 -newkey rsa:2048 -nodes -days 30 -subj "/CN=gorgone robot tests database CA" \
        -addext "basicConstraints=critical,CA:TRUE" -keyout ca-key.pem -out ca.pem
    openssl req -newkey rsa:2048 -nodes -subj "/CN=mariadb" -keyout server-key.pem -out server.csr
    printf 'subjectAltName=DNS:mariadb,DNS:localhost,IP:127.0.0.1\n' > server.ext
    openssl x509 -req -in server.csr -CA ca.pem -CAkey ca-key.pem -CAcreateserial -days 30 \
        -extfile server.ext -out server.pem
    # the database server does not run as root
    chmod 644 ./*.pem
    # mysql command line clients of the gorgone container
    printf '[client]\nssl-ca=%s/ca.pem\n' "$dir" > client.cnf
    touch ready
fi
exec sleep infinity
