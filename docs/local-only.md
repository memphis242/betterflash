# Local only cards and decks

Mark a card or deck **local only** to keep its content away from remote models
and services. Use **Mark local only** in the card or deck actions menu. The same
item removes the mark, and both changes can be undone.

A deck's mark covers its subdecks and all of their cards. A card or subdeck can
also have its own mark, which remains when it moves elsewhere. Moving a card out
of a marked deck removes the protection it inherited. The device symbol in the
library and the **Local only** badge show the effective state; the tooltip says
whether it comes from the record or from a deck above it.

## What a mark blocks

| Service | Marked content |
| --- | --- |
| Remote language model | Refused with an explanation. Nothing switches provider automatically. |
| Deck check, tagging, deck, queue, and checkpoint summaries with a remote model | Marked cards are skipped and the count is shown. The run is refused if every card is marked. |
| Remote search embeddings | Marked cards are found by literal and fuzzy text only. |
| Web search | Never used, even with a local language model. |
| Groq speech recognition | The microphone is not captured while a marked card is reviewed. |
| Remote voices | The text is not sent. Saved recordings and on-device voices still play. |

Ask AI cannot retrieve marked cards through its tools when the model is remote.
A chat that already cites a card which is now marked cannot continue with a
remote model; start a new chat or select the local provider. Similar and atomic
cards made from a marked card carry the mark, including unsaved drafts.

**Remote** means the remote provider in Settings, even if its endpoint is on
this computer. The operating system's speech engine counts as local.

## What a mark does not cover

- Sync, exports, and backups contain marked content. They are not model services.
- Text typed by the user, such as a search query or a chat question about an
  unmarked card, is not checked for similarity to marked content.
- A deck's name, description, and tag vocabulary belong to the deck. If the deck
  is unmarked they can be sent, including vocabulary tags that a local scan
  suggested from marked cards. Mark the deck when its tags are sensitive.
- Content sent before it was marked cannot be recalled.

## Enforcement

`ContentScope` names the cards and decks each request carries, and every service
that can leave the device requires one. `LocalOnlyIndex` compares it with the
current snapshot immediately before sending, so a mark also applies to queued
work and retries. Content whose origin is unknown is restricted when the
collection has any mark, and all collection content is restricted until the
collection has loaded.

## Storage and sync

Schema 11 stores `local_only` on decks and notes, and `deleted_local_only`
remembers the mark of a deleted record so that restoring it cannot remove
protection. A damaged stored value counts as marked. Portable version 8 includes
the marks. Importing one onto an identical saved record adds the mark.

The mark has its own order in sync. An event without `localOnly` preserves it,
`true` sets it, and only an explicit unmark sends `false`. An edit from a device
that still sees the mark sets it again, which errs toward protection. Conflict
decisions and checkpoint restores never remove a current mark.

**Update the app on every device, and sync, before relying on a mark.** Older
versions ignore it, and a device that has not synced does not know about it.
