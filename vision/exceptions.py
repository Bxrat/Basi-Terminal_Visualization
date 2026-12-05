class BridgeNotAvailable(Exception):
    pass


class BridgeProtocolError(Exception):
    pass


class SourceNotSupported(Exception):
    pass


class SourceNotFound(Exception):
    pass


class SourceLost(Exception):
    # a live source (camera) stopped delivering frames while running
    pass
