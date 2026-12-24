"""A small bot framework over libclack_client (ctypes, standard library only).

    from clack_bot import Bot

    bot = Bot.from_env()

    @bot.command("hello", usage="[name]", description="Say hello")
    def hello(event):
        event.reply("Hello, " + (event.value or event.user_name))

    bot.run()

Handlers run one at a time on the thread that called run().
"""

import ctypes
import ctypes.util
import json
import logging
import os
import pathlib
import sys
import tempfile
import time

ABI_VERSION = 1
NAME_BYTES = 64
IDENTITY_BYTES = 32
HISTORY_NONE = 2**63 - 1

EVENT_SECURED = 1
EVENT_SIGNED_IN = 2
EVENT_DISCONNECTED = 3
EVENT_CHANNEL = 4
EVENT_USER = 5
EVENT_MESSAGE = 6
EVENT_ERROR = 8
EVENT_INTERACTION = 9

KIND_COMMAND = 1
KIND_ACTION = 2

log = logging.getLogger("clack_bot")


class ClackError(Exception):
    pass


class _Event(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_uint32),
        ("error", ctypes.c_int32),
        ("channel_id", ctypes.c_uint64),
        ("message_id", ctypes.c_uint64),
        ("user_id", ctypes.c_uint64),
        ("sent_at_ms", ctypes.c_int64),
        ("is_dm", ctypes.c_uint8),
        ("is_online", ctypes.c_uint8),
        ("will_retry", ctypes.c_uint8),
        ("is_new_identity", ctypes.c_uint8),
        ("has_more", ctypes.c_uint8),
        ("name", ctypes.c_char * NAME_BYTES),
        ("identity", ctypes.c_uint8 * IDENTITY_BYTES),
        ("text", ctypes.c_void_p),
        ("text_len", ctypes.c_uint32),
    ]


class _Options(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("host", ctypes.c_char_p),
        ("port", ctypes.c_uint16),
        ("use_tls", ctypes.c_uint8),
        ("create_account", ctypes.c_uint8),
        ("user_name", ctypes.c_char_p),
        ("password", ctypes.c_char_p),
        ("session_token", ctypes.c_void_p),
        ("pinned_identity", ctypes.c_void_p),
    ]


class _Interaction(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("kind", ctypes.c_uint32),
        ("interaction_id", ctypes.c_uint64),
        ("user_id", ctypes.c_uint64),
        ("channel_id", ctypes.c_uint64),
        ("message_id", ctypes.c_uint64),
        ("issued_at_ms", ctypes.c_int64),
        ("name", ctypes.c_char * NAME_BYTES),
        ("user_name", ctypes.c_char * NAME_BYTES),
        ("value", ctypes.c_void_p),
        ("value_len", ctypes.c_uint32),
    ]


def _copy_text(pointer, length):
    return ctypes.string_at(pointer, length).decode("utf-8") if pointer and length else ""


def _library_candidates(explicit):
    if explicit:
        return [explicit]
    names = {"darwin": "libclack_client.dylib", "win32": "clack_client.dll"}
    name = names.get(sys.platform, "libclack_client.so.1")
    here = pathlib.Path(__file__).resolve().parent
    root = here.parents[1]
    found = [str(p) for p in (here / name, root / "build/release" / name, root / "build/debug" / name) if p.exists()]
    installed = ctypes.util.find_library("clack_client")
    return found + ([installed] if installed else []) + [name]


def load_library(path=None):
    """Load libclack_client: `path`, else next to this file, else build/, else the system."""
    problems = []
    for candidate in _library_candidates(path or os.environ.get("CLACK_CLIENT_LIB")):
        try:
            lib = ctypes.CDLL(candidate)
        except OSError as error:
            problems.append(str(error))
            continue
        _declare(lib)
        if lib.clack_abi_version() != ABI_VERSION:
            raise ClackError("libclack_client has another ABI version")
        return lib
    raise ClackError("libclack_client not found; set CLACK_CLIENT_LIB. " + "; ".join(problems))


def _declare(lib):
    client, text = ctypes.c_void_p, ctypes.c_char_p
    u64, i32 = ctypes.c_uint64, ctypes.c_int32
    signatures = {
        "clack_abi_version": (ctypes.c_uint32, []),
        "clack_error_string": (text, [i32]),
        "clack_client_create": (i32, [ctypes.POINTER(client)]),
        "clack_client_destroy": (None, [client]),
        "clack_client_connect_bot": (i32, [client, ctypes.POINTER(_Options), text]),
        "clack_client_send_text": (i32, [client, u64, text, ctypes.c_size_t]),
        "clack_client_send_card": (i32, [client, u64, text, text]),
        "clack_client_request_history": (i32, [client, u64, u64]),
        "clack_client_poll": (i32, [client, ctypes.POINTER(_Event)]),
        "clack_client_wait": (None, [client, i32]),
        "clack_client_register_command": (i32, [client, text, text, text]),
        "clack_client_interaction": (i32, [client, ctypes.POINTER(_Interaction)]),
        "clack_client_respond": (i32, [client, u64, i32, text, text]),
    }
    for name, (result, arguments) in signatures.items():
        function = getattr(lib, name)
        function.restype = result
        function.argtypes = arguments


def _encode(value):
    raw = value.encode("utf-8")
    if b"\0" in raw:
        raise ValueError("text must not contain NUL")
    return raw


def _encode_card(card):
    return None if card is None else json.dumps(card, ensure_ascii=False).encode("utf-8")


class Interaction:
    """Somebody ran a command or used a card. Answer within 15 minutes, at most 5 times."""

    def __init__(self, bot, raw):
        self._bot = bot
        self.id = raw.interaction_id
        self.is_command = raw.kind == KIND_COMMAND
        self.name = raw.name.decode("utf-8")
        self.value = _copy_text(raw.value, raw.value_len)
        self.user_id = raw.user_id
        self.user_name = raw.user_name.decode("utf-8")
        self.channel_id = raw.channel_id
        self.message_id = raw.message_id

    def reply(self, text):
        """Answer so that only the person who asked sees it."""
        self._bot._respond(self.id, False, text, None)

    def announce(self, text, card=None):
        """Answer in the channel."""
        self._bot._respond(self.id, True, text, card)


class Message:
    def __init__(self, raw, text, user_name):
        self.id = raw.message_id
        self.channel_id = raw.channel_id
        self.user_id = raw.user_id
        self.user_name = user_name
        self.text = text
        self.sent_at_ms = raw.sent_at_ms


class Bot:
    def __init__(self, host, name, token, port=7200, use_tls=True, hub_key_file=None, library=None):
        self._host, self._port, self._use_tls = host, port, use_tls
        self._name, self._token = name, token
        self._hub_key_file = pathlib.Path(hub_key_file or f"{name}.hubkey")
        self._library = library
        self._lib = None
        self._client = ctypes.c_void_p()
        self._commands, self._actions = {}, {}
        self._on_message, self._on_ready, self._ticks = [], [], []
        self._is_signed_in = False
        self._stop = False
        self.user_id = 0
        self.users, self.channels = {}, {}

    @classmethod
    def from_env(cls):
        """Settings from CLACK_HOST, CLACK_PORT, CLACK_TLS, CLACK_BOT_NAME, CLACK_BOT_TOKEN, CLACK_HUB_KEY_FILE."""
        missing = [k for k in ("CLACK_HOST", "CLACK_BOT_NAME", "CLACK_BOT_TOKEN") if not os.environ.get(k)]
        if missing:
            raise SystemExit("Set " + ", ".join(missing) + " (see tools/bots/README.md).")
        logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
        return cls(
            os.environ["CLACK_HOST"],
            os.environ["CLACK_BOT_NAME"],
            os.environ.pop("CLACK_BOT_TOKEN"),
            port=int(os.environ.get("CLACK_PORT", "7200")),
            use_tls=os.environ.get("CLACK_TLS", "1") != "0",
            hub_key_file=os.environ.get("CLACK_HUB_KEY_FILE"),
        )

    def command(self, name, usage="", description=""):
        """Decorator: handle /name. Needs the 'Commands & buttons' permission."""
        def add(handler):
            self._commands[name] = (usage, description, handler)
            return handler
        return add

    def action(self, action_id):
        """Decorator: handle a button or menu whose id is `action_id`."""
        def add(handler):
            self._actions[action_id] = handler
            return handler
        return add

    def on_message(self, handler):
        """Decorator: handle new messages. Needs 'Read messages'; encrypted messages are never delivered."""
        self._on_message.append(handler)
        return handler

    def on_ready(self, handler):
        """Decorator: called after every sign-in."""
        self._on_ready.append(handler)
        return handler

    def every(self, seconds):
        """Decorator: call the handler about every `seconds` while signed in."""
        def add(handler):
            self._ticks.append([seconds, 0.0, handler])
            return handler
        return add

    def channel_id(self, name):
        """Id of a channel the bot is in, or None."""
        wanted = name.lstrip("#")
        return next((i for i, n in self.channels.items() if n == wanted), None)

    def send(self, channel_id, text, card=None):
        """Post in a channel the bot is in."""
        raw = _encode(text)
        if card is None:
            self._check(self._lib.clack_client_send_text(self._client, channel_id, raw, len(raw)))
        else:
            self._check(self._lib.clack_client_send_card(self._client, channel_id, raw, _encode_card(card)))

    def stop(self):
        self._stop = True

    def run(self):
        """Connect and serve until stop() or Ctrl+C. Reconnects by itself."""
        self._lib = load_library(self._library)
        self._check(self._lib.clack_client_create(ctypes.byref(self._client)))
        try:
            self._connect()
            while not self._stop:
                self._lib.clack_client_wait(self._client, 500)
                self._drain()
                self._run_ticks()
        except KeyboardInterrupt:
            pass
        finally:
            self._lib.clack_client_destroy(self._client)
            self._client = ctypes.c_void_p()

    def _check(self, code):
        if code != 0:
            raise ClackError(self._lib.clack_error_string(code).decode("utf-8"))

    def _respond(self, interaction_id, is_public, text, card):
        self._check(self._lib.clack_client_respond(self._client, interaction_id, int(is_public), _encode(text),
                                                   _encode_card(card)))

    def _connect(self):
        options = _Options()
        options.struct_size = ctypes.sizeof(_Options)
        options.host = _encode(self._host)
        options.port = self._port
        options.use_tls = int(self._use_tls)
        options.user_name = _encode(self._name)
        pinned = self._read_hub_key()
        if pinned is not None:
            options.pinned_identity = ctypes.cast(pinned, ctypes.c_void_p)
        token, self._token = self._token, None
        self._check(self._lib.clack_client_connect_bot(self._client, ctypes.byref(options), _encode(token)))

    def _read_hub_key(self):
        if not self._hub_key_file.exists():
            return None
        raw = bytes.fromhex(self._hub_key_file.read_text().strip())
        if len(raw) != IDENTITY_BYTES:
            raise ClackError(f"{self._hub_key_file} does not hold a hub key")
        return ctypes.create_string_buffer(raw, IDENTITY_BYTES)

    def _on_secured(self, raw):
        key = bytes(raw.identity).hex()
        if not self._hub_key_file.exists():
            write_atomic(self._hub_key_file, key + "\n")
            log.info("first contact: pinned the hub key %s in %s", key, self._hub_key_file)

    def _drain(self):
        raw = _Event()
        while not self._stop and self._lib.clack_client_poll(self._client, ctypes.byref(raw)) == 1:
            self._dispatch(raw)

    def _dispatch(self, raw):
        if raw.type == EVENT_SECURED:
            self._on_secured(raw)
        elif raw.type == EVENT_SIGNED_IN:
            self._on_signed_in(raw)
        elif raw.type == EVENT_USER:
            self.users[raw.user_id] = raw.name.decode("utf-8")
        elif raw.type == EVENT_CHANNEL:
            self.channels[raw.channel_id] = raw.name.decode("utf-8")
            if self._on_message:
                self._check(self._lib.clack_client_request_history(self._client, raw.channel_id, HISTORY_NONE))
        elif raw.type == EVENT_MESSAGE:
            self._on_text(raw)
        elif raw.type == EVENT_INTERACTION:
            self._on_interaction()
        elif raw.type == EVENT_ERROR:
            log.warning("server refused a request: %s", self._lib.clack_error_string(raw.error).decode("utf-8"))
        elif raw.type == EVENT_DISCONNECTED:
            self._is_signed_in = False
            reason = self._lib.clack_error_string(raw.error).decode("utf-8")
            log.warning("disconnected: %s", reason)
            if not raw.will_retry:
                raise ClackError(f"the server refused this bot: {reason}")

    def _on_signed_in(self, raw):
        self.user_id = raw.user_id
        self._is_signed_in = True
        for name, (usage, description, _) in self._commands.items():
            self._check(self._lib.clack_client_register_command(self._client, _encode(name), _encode(usage),
                                                                _encode(description)))
        log.info("signed in as %s", self._name)
        for handler in self._on_ready:
            self._call(handler)

    def _on_text(self, raw):
        if raw.user_id == self.user_id:
            return
        message = Message(raw, _copy_text(raw.text, raw.text_len), self.users.get(raw.user_id, ""))
        for handler in self._on_message:
            self._call(handler, message)

    def _on_interaction(self):
        raw = _Interaction()
        raw.struct_size = ctypes.sizeof(_Interaction)
        if self._lib.clack_client_interaction(self._client, ctypes.byref(raw)) != 1:
            return
        event = Interaction(self, raw)
        handler = self._commands.get(event.name, (None, None, None))[2] if event.is_command \
            else self._actions.get(event.name)
        if handler is None:
            log.warning("no handler for %s", event.name)
            return
        self._call(handler, event)

    def _run_ticks(self):
        now = time.monotonic()
        for tick in self._ticks:
            if self._is_signed_in and now >= tick[1]:
                tick[1] = now + tick[0]
                self._call(tick[2])

    @staticmethod
    def _call(handler, *arguments):
        try:
            handler(*arguments)
        except Exception:
            log.exception("%s failed", getattr(handler, "__name__", "handler"))


def write_atomic(path, text):
    """Replace a file in one step, readable by its owner only."""
    path = pathlib.Path(path)
    handle, temporary = tempfile.mkstemp(dir=str(path.parent), prefix=path.name)
    try:
        with os.fdopen(handle, "w", encoding="utf-8") as out:
            out.write(text)
        os.replace(temporary, path)
    except BaseException:
        os.unlink(temporary)
        raise
