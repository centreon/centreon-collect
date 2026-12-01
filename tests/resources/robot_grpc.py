"""gRPC for the Robot resources: `from robot_grpc import grpc`, never `import grpc`.

Robot hosts gRPC servers (the OTLP collector) and starts every process under
test. With Python < 3.10, subprocess creates them with fork(): the gRPC fork
handlers then run in the child, which can abort before it executes the command.
gRPC is therefore loaded here without its fork handlers.

The variable is restored after the import so that Engine and Broker, started
from Robot, keep the default gRPC behaviour.
"""
import os
import sys

if "grpc" in sys.modules:
    raise ImportError(
        "grpc is already loaded with its fork handlers: use 'from robot_grpc import grpc'")

_NAME = "GRPC_ENABLE_FORK_SUPPORT"
_previous = os.environ.get(_NAME)
os.environ[_NAME] = "0"
import grpc  # noqa: E402

if _previous is None:
    del os.environ[_NAME]
else:
    os.environ[_NAME] = _previous

# Private API, absent from some gRPC versions: checked only where it exists.
_fork_support_enabled = getattr(
    sys.modules.get("grpc._cython.cygrpc"), "is_fork_support_enabled", None)
if _fork_support_enabled is not None and _fork_support_enabled():
    raise ImportError(
        "gRPC kept its fork handlers despite GRPC_ENABLE_FORK_SUPPORT=0")

__all__ = ["grpc"]
