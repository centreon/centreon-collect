"""Load gRPC without its fork handlers. Import this module before grpc.

Robot hosts gRPC servers (the OTLP collector) and starts every process under
test. With Python < 3.10, subprocess creates them with fork(): the gRPC fork
handlers then run in the child, which can abort before it executes the command.

The variable is restored after the import so that Engine and Broker, started
from Robot, keep the default gRPC behaviour.
"""
import os
import sys

if "grpc" in sys.modules:
    raise ImportError(
        "grpc is already loaded with its fork handlers: import grpc_no_fork before grpc")

_NAME = "GRPC_ENABLE_FORK_SUPPORT"
_previous = os.environ.get(_NAME)
# Debug only, not to be merged: guard neutralised to prove the regression test.
import grpc  # noqa: E402,F401

if _previous is None:
    os.environ.pop(_NAME, None)
else:
    os.environ[_NAME] = _previous
