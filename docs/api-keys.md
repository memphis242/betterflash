# Reusing API keys

On Android, choose **Enter key** or **Replace key** to open a masked
editor. Save or cancel before switching providers. **Reuse key** lists
compatible sources for the same origin. Android Keystore protects stored
credentials on this device. Enter credentials on each device or transfer saved keys over USB.

On desktop, each remote model configuration has one masked API-key field. Click it or
choose **Reuse saved key** above it to select a key entered on another model
settings page. Continue typing to enter a new key for the current feature.
Typing does not replace the active key until **Save key** is pressed.
Selecting an existing key changes the reference used by that connection;
it does not copy the secret into another keyring entry.

## Transfer saved keys from Linux to Android

Use a trusted computer and USB cable. Enable USB debugging on the phone,
authorize the computer, and connect just one Android device over USB. Install
Android SDK Platform-Tools and start its local server with `adb start-server`.
BetterFlash uses the server on 127.0.0.1 port 5037 and selects the USB transport.

1. On Android open **Settings > Language model > Receive API keys over USB**.
   Keep BetterFlash in the foreground. The receiver expires after two minutes.
2. On Linux open **Settings > Language model > Transfer API keys to Android**.
   Choose up to 24 saved entries and press **Connect**. To check the connection
   without sending any credentials, choose **Test USB** instead.
3. Compare all four groups of the verification code on both screens. Cancel
   if they differ. Confirm **Codes match** on the computer, then review the
   feature names and provider addresses on the phone and approve saving.
4. Wait for confirmation. Select the intended provider and model on the phone.
   Use **Reuse key** for another feature on the same origin. **Test model** can
   incur charges. Enable semantic matching separately after testing search.

Each connection uses TLS 1.3 with an ephemeral certificate. Comparing the
session codes authenticates the connection. The transfer creates no plaintext
export file. It skips environment and session credentials and excludes sync
tokens. It does not copy model or endpoint settings, key reuse selections,
or the collection. The phone saves accepted keys in its Keystore-protected
storage. Existing keys block the request before credentials are sent.
If storage fails partway through, check the phone's list of saved keys.
Retry with only the missing entries. If delivery is uncertain, check the
phone before retrying. Close the receiver and turn off USB debugging when
you finish if you no longer need it.

Key names come from the page where they were entered:

| Settings page | Key name |
| --- | --- |
| Voice > Speech recognition | `speech-recognition-api-key` |
| Voice > Speech output | `speech-output-api-key` |
| Language model | `language-model-api-key` |
| Search | `embedding-api-key` |

The picker also shows the provider address. Keys for different provider
addresses can have the same page-based name, but remain separate entries.
Only keys with the same scheme, host, and effective port as the connection
are offered for reuse. Changing an endpoint to another provider does not carry
the previous provider's key with it.

For example, save a Groq key in Speech recognition, then select
`speech-recognition-api-key` in the remote Speech output or Language model
settings configured for `https://api.groq.com`. Model availability and account
permissions still depend on the provider. A key alone does not enable an
endpoint the provider does not offer.

For remote Search, save the endpoint first, then select or enter its API key.
You can leave the model empty while configuring the key, fetch the model list,
and save the connection again after choosing a model. A compatible embedding
model is required for search; a chat model cannot
substitute for one. Groq's public API reference does not document an embedding
endpoint, so use local embeddings or a compatible embedding provider.
[Groq API reference](https://console.groq.com/docs/api-reference)

## Updating and removing keys

Edit or clear a shared key from its source settings page. Every connection
referencing that key sees the update. Switching a connection back to its own
key leaves the shared source key intact. Changing the source page's model
location to Local does not remove its saved remote key.

If the source page now uses a different provider, switch it to the provider
address shown beside the shared key and choose its own feature key. The
original key remains associated with that address.

Existing keys retain their current keyring entries and receive the automatic
page-based names. Independently entered keys remain separate even if their
secret values happen to match. No key is merged or deleted automatically.

## Storage

The desktop Secret Service keyring stores the secrets. Application settings
contain only source names, provider addresses, and selected key identifiers.
Key values stay out of collection data, backups, synchronization payloads,
logs, and readable QML properties.

Provider associations for older keyring entries are pinned in the keyring
itself. If that association cannot be saved, Settings explains how to restore
access; the older key is retained.

The status beside the controls distinguishes a key saved on this computer
from one available only for the current session or supplied through an
environment variable. Reusing a session-only key does not make it persistent.
If a selected key is removed or unavailable, the connection keeps its selected
reference and reports the missing key instead of substituting another one.

Synchronization access tokens remain separate from the model API-key picker.

## Available remote models

Opening an empty remote model selector fetches the provider's model list. The
configured model remains visible while the available choices load. The button
beside the selector also fetches or refreshes the list. Opening Settings alone
does not start model discovery.
Select a returned model or enter an identifier manually. Fetching the list
does not run inference or change the configured model. Opening Settings does
not fetch automatically.

Groq provides a combined list at `https://api.groq.com/openai/v1/models`.
BetterFlash groups the known Whisper and speech-output model families for the
speech selectors. Other or newly introduced identifiers remain enterable
manually. Compatible providers that do not describe model capabilities may
return a combined list; choose a model suitable for the feature.
[Groq model list](https://console.groq.com/docs/models)

Requests use the selected provider key and the same provider address as the
configured endpoint. Changing a provider or credential discards its fetched
list. Errors leave the selected model intact.
