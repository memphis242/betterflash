# Native application architecture

```mermaid
flowchart TB
    UI[Qt Quick interface and keyboard actions] --> Controller[AppController]
    Controller --> Database[SQLite worker thread]
    UI --> Renderer[Native Markdown and TeX renderer]
    UI --> Media[Image import pool]
    UI --> Voice[Voice controller]
    Voice --> Audio[Audio conversion and recognition worker]
    Voice --> Speech[Managed local speech or explicit provider]
    UI --> Summary[Local model or explicit provider summary]
    UI --> Search[Staged card search worker]
    Search --> Embeddings[Native ONNX embeddings and local cache]
    Search --> Encoding[Optional BYOK encoding endpoint]
    UI --> Atomicize[Optional saved-card split proposals]
    Atomicize --> Database
    UI --> Sync[Sync controller]
    Sync --> Database
    Sync --> Server[Authenticated master ledger and media server]
```

## Ownership and responsiveness

The interface, Qt networking objects, speech synthesis, and native text painting
belong to the application thread. A dedicated worker owns its SQLite connection
and all database transactions. Queued signals publish completed snapshots and
review sessions; the interface displays a selected grade after its durable
transaction commits. Grading advances after the commit; previous/next navigation is also explicit. Audio capture, sample conversion, voice activity detection,
and local recognition have a separate worker thread. Image validation
and content-addressed import run in the Qt thread pool.

Network operations are asynchronous and have timeouts and response limits.
Provider changes, cancellation, and card changes invalidate recognition epochs.
Markdown rebuilds are coalesced; rendered math and decoded images are cached.
Formula painting remains on the graphics thread. The prototype uses snapshot
lists rather than a paged database model, so very large collections still need
profiling and a paged model before making performance claims. The November
2026 audit measured roughly 3.5 seconds to initialize and 2.1 seconds to save
and publish a snapshot for 100,000 short synthetic cards. Sharing immutable
weakness summaries reduced the worker probe's peak resident memory from about
974 MiB to 798 MiB, but this does not bound the complete application's memory.
Paged library models and incremental publication remain architectural work;
the record validation limit is not a responsiveness guarantee.

The desktop application uses native ONNX Runtime for local semantic retrieval.
The selected embedding model downloads on first semantic search; text matching
continues while it downloads or if semantic search is disabled. No browser
engine, Electron or Python runtime is required. The independent sync server
uses Python 3.11 or newer and Pillow for attachment validation. See
[sync deployment](sync.md) for its dependencies and protocol requirements.

Language-model inference uses native llama.cpp with bounded contexts, response
limits, cancellation, and hardware-aware profile selection. Automatic desktop
selection chooses Gemma 4 E2B on machines with at least 12 GiB RAM and LFM 2.5
350M on smaller systems; Android selects LFM 2.5 350M. Automatic acceleration
uses a suitable GPU backend when enough memory is available and otherwise falls
back to CPU. Models and inference contexts are released after each operation.
Managed speech assets are downloaded and validated on supported Fedora x86-64
systems. Android speech remains a draft until compatible native packages are
built and verified on a device. See [local model support](local-models.md).

Card search has its own worker thread and SQLite embedding cache, separate from
the collection database. Queries publish literal results, then fuzzy results,
then cosine-ranked semantic matches. Epochs discard obsolete work and replies.
Model inference uses a bounded CPU pool. Remote embeddings are optional and
reuse provider credentials only after an explicit choice and origin check.
See [search](search.md) for model identity, cache bounds and provider limits.

## Collection and credentials

Source notes, independent review variants, review history, deletion
tombstones, device metadata, and the local append-only change ledger live in local SQLite.
Each user mutation and its event are one transaction. Review queues are temporary
session state. Attached images live beside the database in `media/`, with
SHA-256 filenames. Collection backups include those image bytes and validate
their names, hashes, formats, dimensions, and decoding before importing records.

Provider keys and server tokens are held by native credential objects, separately
from collection data. Desktop persistence uses Secret Service through bounded,
serialized `secret-tool` processes. An unavailable keyring means session-only
storage. Keys are never exposed as readable QML properties. Android encrypts credentials in private preferences using a Keystore key.

A shared native API-key registry owns model credentials. Each consumer stores
an origin-scoped reference to an entry named after its source settings page.
Reuse resolves directly to that entry, without alias chains or another keyring
copy. Resolution checks the scheme, host, and effective port; changing providers
cannot silently carry a credential to the new origin. Settings retain only
non-secret catalog metadata and references. Sync tokens use their separate
credential store. See [API-key reuse](api-keys.md).

Legacy service names are authorized only by an immutable source-to-origin map
in the desktop keyring. User-writable catalog metadata cannot assign an older
broad keyring service to another provider. The registry waits for the map before
resolving legacy entries and fails closed if it cannot verify the association.

## Interface and platform boundaries

QML supplies one shared interface with fixed top bars, bounded content areas,
modal editors, and a collapsible left navigation pane with a persistent icon
rail. IBM Plex Mono is embedded for the interface and Markdown text. A narrow window opens card
details in a modal instead of shrinking the card list. Preferences persist
themes, keyboard bindings, page selection, and detail-pane sizing.
Review's idle view contains a bounded horizontal deck browser, an optional deck
tree, actual queue counts, and a large start action in the lower portion of the
page. Deck parents are stored and synchronized independently of their names.
Active review fills the Review page, with a pinned header and grading controls
around a bounded Markdown view inside a rounded card container. Pause sits beside
the deck title. The collapsible ledger queue retains every card in session order,
instantiating only cards near the viewport. Viewport position controls upcoming
card disclosure and haze while card widths and gaps stay fixed. Bounds keep the
first and final cards from moving past the center. Selection and grading center
the active card with a short easing animation. Dragging, wheel input, or the scrollbar
interrupts the animation; the persisted Reduce motion preference bypasses it.
A Return to active card control appears
when the card is outside the viewport; a persistent scrollbar maps the extent.

A previous/next arrow bar spans each side of the main card. One tag capsule
appears in each preview and all tags appear above the prompt. The queue can be
collapsed without hiding progress or navigation. The 26 px Cut ribbon progress
bar has a square left edge, a broad arrow tip, and a subdued neutral track. Reviewed slots
use the same outcome colors as the queue and grades, separated by transparent
slanted cuts. Ungraded slots form a continuous neutral track. Leaving Review
pauses the timer and retains the queue. A timer sits above the controls, and a
rounded Reveal
answer cover sits below the prompt.

The worker owns the ordered session list, including graded items. A grade advances
to the next pending item after it is saved. The final graded card remains open
until Finish review. Corrections reuse the original review identifier,
timestamp, response duration, and pre-review scheduling baseline. They do not
increment the review count again. A correction after leaving the card requires
confirmation. Each correction and its outgoing event commit together. The list
of pending cards exposed to summaries contains only ungraded items.

The Android draft uses the same native modules. Its build preflight checks the
matching Qt kit, host tools, full JDK, SDK, NDK, and OpenSSL libraries. Voice is
disabled when Android leaves the foreground. A foreground audio service,
Bluetooth routing, background controls, and device lifecycle verification remain
required for the eventual hands-free phone experience.
