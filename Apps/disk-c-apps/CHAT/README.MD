# CHAT.COM — Chat for an Ollama Server

`CHAT.COM` is a CP/M chat client for an [Ollama](https://ollama.com) server on
the LAN. It sends OpenAI-compatible JSON to Ollama's `/v1/chat/completions`
API and streams the reply to the console.

The dcc C11 client links `../COMMON/DXSVC.C` and uses ROMLESS-SVC/1 on ports
2/3/4. ENV requests are length-delimited group `0x30` transactions. Chat group
`0x50` receives APPEND blocks of at most 2047 bytes, then an explicit SUBMIT;
The reply streams through back-to-back READ_CHUNK transactions of up to 256
bytes; each also returns the stream status, so there is no separate STATUS poll
or sleep. Millisecond timer 1 in group `0x10` ends the reply after 30 s without
data. When a reply ends with
status FAILED (3), the error text is shown but neither it nor the unanswered
message is kept in the history; just retry.

Build with `dccmake` for `build/CHAT.COM` without installing a disk image.
Run `sh ./test-services.sh` for native tests of CHAT.SYS loading, APPEND sizing, ENV payloads,
chunk handling, the idle deadline, response formatting, failed turns, exact JSON and buffer
bounds. These stub service operations; they do not test live HTTP streaming.

## Setup

On the Z80 ROMless SBC, open the USB console configuration (`Ctrl-]` then
`c`) and choose `3 - Ollama chat`. The wizard asks for the server IP address,
lists the models installed on the server for you to pick from, then asks for
the maximum tokens and temperature. The Pico connects to
`http://IP:11434/v1/chat/completions`.

| Variable | Default | Purpose |
|---|---|---|
| `CHAT_SERVER_IP`   | —           | Ollama server IPv4 address (read by the firmware) |
| `CHAT_MODEL`       | `gemma3:1b` | Model name sent in each request |
| `CHAT_MAX_TOKENS`  | `1024`      | `max_tokens` in each request |
| `CHAT_TEMPERATURE` | `0.7`       | Sampling temperature; `default` omits it so the model's default applies |

The values can also be changed with `ENV NAME=value`; `CHAT.COM` reads them
when it starts and seeds missing ones.

Every request sends `"reasoning_effort":"none"`, which Ollama maps to
thinking off, so replies start without a hidden thinking phase.

The ESP32 firmware and the desktop host emulator use a full URL instead of
`CHAT_SERVER_IP`: set `CHAT_PROVIDER=compatible` and
`CHAT_ENDPOINT=http://IP:11434/v1/chat/completions`.

For the Ollama server itself to accept connections from the Altair and use a
useful context window, configure it as below.

---

# Ollama Environment Configuration Guide

This guide explains how to install Ollama on Linux and configure environment variables for the server (Systemd) to enable network access and a larger context window.

## 1. Install Ollama on Linux

The official install script downloads the latest Ollama release, installs the `ollama` binary, and registers it as a systemd service.

Run the following in your terminal:

```bash
curl -fsSL https://ollama.com/install.sh | sh
```

Verify the installation:

```bash
ollama --version
systemctl status ollama
```

> **Note:** The installer creates an `ollama` system user and enables the `ollama.service` unit so the server starts automatically on boot.

## 2. Edit the Service Configuration

Use the `systemctl edit` command to create a persistent override for the Ollama service. This ensures your settings are not lost when Ollama is updated.

Run the following command in your terminal:

```bash
sudo systemctl edit ollama.service
```

## 3. Add Environment Variables

An editor will open (usually Nano). Paste the following block exactly as shown:

```ini
[Service]
Environment="OLLAMA_HOST=0.0.0.0"
Environment="OLLAMA_CONTEXT_LENGTH=8192"
```

- **To Save:** Press `Ctrl + O`, then `Enter`.
- **To Exit:** Press `Ctrl + X`.

### Key Settings

- **`OLLAMA_HOST=0.0.0.0`** — Allows the server to accept connections from any device on your local network (e.g., your laptop or tablet).
- **`OLLAMA_CONTEXT_LENGTH=8192`** — Sets the default context window to 8,192 tokens for all models.

## 4. Restart the Service

To apply the changes, you must reload the systemd manager configuration and restart the service:

```bash
# Reload systemd manager configuration
sudo systemctl daemon-reload

# Restart the Ollama service
sudo systemctl restart ollama
```

## 5. Verify Success

To verify that the settings have been applied correctly, check the status of the service:

```bash
systemctl status ollama
```

You can also verify the network listener is active on all interfaces:

```bash
netstat -tulpn | grep 11434
```

If successful, you will see `0.0.0.0:11434` in the output.
