UNREAL_HOST = "127.0.0.1"
UNREAL_PORT = 55258
CONNECT_TIMEOUT = 5
# Allow the bridge's default 600-second game-thread timeout to return a structured receipt.
COMMAND_TIMEOUT = 630

# Backward-compatible alias for external scripts that imported the old name.
SOCKET_TIMEOUT = CONNECT_TIMEOUT
