#!/bin/bash

getent group centreon-engine || groupadd centreon-engine

#sed -i -r 's/(\$\{DBUserRoot\}\s*)root_centreon/\1root/g' resources/db_variables.resource
ulimit -c unlimited
sysctl -w kernel.core_pattern=/tmp/core-%e.%p.%h.%t

# Without it, a process started by Robot can abort in the gRPC fork handlers
# of the Python package (seen on alma9, Python 3.9).
export GRPC_ENABLE_FORK_SUPPORT=0

robot -L TRACE $*
rep=$(date +%s)
mkdir $rep
mv report.html log.html output.xml $rep
if [ -f processing.log ] ; then
  mv processing.log $rep
fi
