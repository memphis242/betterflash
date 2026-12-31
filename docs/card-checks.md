# Card correctness and completeness checks

Cards and decks marked [local only](local-only.md) are never sent to a remote
model or service.

The new card, edit card, generated draft, and Atomicize candidate editors offer
**Check correctness** and **Check completeness** before saving. Each action
checks a snapshot of the current unsaved front and back, using the configured
language model. A correctness check examines factual accuracy and internal
logic. A completeness check looks for missing answer components, necessary
qualifications, and misleading partial truths within the question's scope.

In these editors, press **Ctrl+Shift+J** for correctness or **Ctrl+Shift+H**
for completeness. Both shortcuts can be changed in Settings. They act on the
active draft and never start a deck check.

The result appears in a separate, bounded dialog with a summary, possible
findings, suggested adjustments, and any retrieved source links. Suggestions
are advisory. Return to the editor to make changes and run another check on
the updated draft. Saving or replacing cards remains an explicit action.
Closing the result dialog cancels an ongoing check. Editor shortcuts are
suspended while the result is open.

Every result is prefaced with a warning: LLMs can be wrong, may have a knowledge
cutoff, and may miss recent changes. Search results can also be incomplete or
misleading. The app reports whether the model actually searched, rather than
implying that allowing search means it consulted evidence. Checks inspect text;
attached images are not sent to the model for visual inspection.

Read-only card detail and saved-card previews expose both checks in the card's
**Card actions** (`...`) menu. The shared library card menu offers them too.
These actions check a snapshot of that card's saved content and keep the preview
open underneath the result. Returning from the check preserves the preview's
side and scroll position. Cards requiring repair cannot be checked from the
menu until they are readable.

## Deck and subdeck checks

The deck actions menu offers **Check correctness** and **Check completeness**.
Each includes the selected deck and all of its subdecks, regardless of the
cards pane's current scope or filters. The dialog shows the number of cards
and configured model before **Start check**. Each card uses one or more model
requests; when web search is enabled, each card may use up to three Tavily
searches. Completeness is assessed within each card's question, rather than
against a curriculum for the whole deck.

Cards are checked sequentially from a snapshot taken at the start. Cards added
or moved into the scope later require a new run, as noted in the dialog. Progress
counts processed cards, including unreadable, changed, or failed cards.
Flagged findings, uncertain results, and cards that could not be checked appear
as they arrive. Select a card to read its justification, suggested adjustments,
and retrieved sources. Cards changed or deleted after checking are identified
as stale. A model or search failure stops remaining requests; cancellation
keeps completed results available until the dialog closes. No unprocessed card
is reported as clean, and a clean result does not guarantee accuracy.

Click to select a flagged card, Ctrl-click to add or remove selections, or
Shift-click to select a range. **Mark selected for follow-up** adds the ordinary
`check-correctness` or `check-completeness` tag to the selected unchanged cards
with model results. Failed and stale checks cannot be marked. Tags are saved
in one transaction with sync events and one undo action; if any selected card
has changed, none are marked. Schedules and existing tags remain intact.

The cards pane shows a **Check follow-up** badge. **Show marked cards** opens
that pane with the appropriate tag filter for the deck and subdecks. The
standard tag filter also finds these cards later. **Dismiss check follow-up**
is available from a marked card's context menu and at the top right of its
card detail or preview. It removes both check tags, preserving other tags and
review schedules. Dismissal is undoable and syncs with the collection.

Saving an existing card clears both follow-up tags as part of the same save.
Opening an editor or canceling edits does not dismiss them. Starting a new
correctness or completeness check for a saved card clears its previous marks
before the model request begins. This also applies to each card reached by a
deck re-run, including checks started from an unsaved edit of an existing
card. New unsaved cards and Atomicize candidates have no saved marks to clear.
Input and configuration errors detected before starting leave marks intact.
Once the reset has been queued, canceling or a later model error does not
restore the old marks. Cards not yet reached by a canceled deck run keep theirs.

Tags persist and sync; model reports are only retained for the open results
dialog. Closing it cancels pending checks.

## Optional web search

Both checks work using the model's intrinsic knowledge. **Settings > Web
search** separately enables Tavily search, off by default. Save an existing
Tavily API key there using the app's credential controls, then enable the
switch. **Test connection** sends one fixed, non-card query to Tavily and uses
one basic search credit, even when web search is disabled. The test reports
connection errors with details and can be canceled. After starting a test, the
fixed input and returned search title, URL, and snippet appear in a selectable,
scrollable panel. The key is scoped to
Tavily's HTTPS origin and stored through the existing secret store; it is not
placed in cards, sync data, or model prompts.

Enabling search allows the model to request up to three basic searches during
an explicitly started card check. Model-generated queries derived from the
card are sent to Tavily. Result snippets are sent to the configured language
model. Searches use the user's Tavily quota and may incur charges under their
account plan. There are no background searches or automatic search retries. The
integration explicitly disables Tavily's automatic search-depth selection.

Remote chat-completion models use native `web_search` function calls, one at a
time. Local models use a structured JSON search-request protocol. Remote
models can also express that JSON action, but the remote endpoint must accept
the tools request when search is enabled. If a provider does not support the
required interface, the error offers model configuration guidance. A failed
search is reported explicitly. **Retry without web search** runs the same draft
through the model without changing the global search setting or leaving the
editor.

The search loop allows at most three searches and a final answer. If a model
requests an unknown tool, malformed call, or invalid query, the app can request
up to two corrections without running those calls or using Tavily credits. The
model may be asked to reconstruct its request when its tool-call envelope cannot
be paired safely. A provider rejection with HTTP 400 and `tool_use_failed` also
uses this correction budget during a tool-enabled turn: the rejected generation
is supplied as bounded, untrusted diagnostic data, never executed. Authentication,
rate-limit, and unrelated request errors do not enter tool correction. If a
remote web-enabled check returns a report that is not
valid JSON, the app may make one additional model request to format that report
using the existing evidence; it cannot start another search. These additional
requests can incur model usage charges. Ask AI similarly permits up to six
retrievals, two tool corrections, and a final answer. At the search or retrieval
limit, OpenAI-compatible requests omit tool definitions and explicitly request
the final answer using the existing evidence. Anthropic retains its native tool
history and disables further tool use through its tool-choice control. Network requests
have time and size limits, and evidence is bounded to the selected model's context budget. The
result indicates shortened evidence. Only source IDs actually supplied to the
model may be cited by structured findings. Source links come from Tavily, are
restricted to HTTP(S), and open only on an explicit click. The app does not
fetch arbitrary source URLs or execute model-requested tools other than search.
Card content and web results are labeled as untrusted data in model prompts.
These precautions constrain tool execution; they do not establish factual
truth or make a language model immune to misleading content.

## Integration choice and validation

Tavily is accessed directly through Qt networking and its REST Search API.
No CLI, Python runtime, browser engine, or MCP server is required by the app.
This follows Tavily's application-integration guidance. A self-hosted SearXNG
service is a possible future alternative, but is not implemented here.

References:

- [Tavily setup guidance](https://www.tavily.com/agent-setup/SKILL.md)
- [Tavily Search API](https://docs.tavily.com/documentation/api-reference/endpoint/search)
- [SearXNG API](https://docs.searxng.org/dev/search_api.html)

Compilation and code
review do not verify live model or Tavily behavior. A real check with a
configured model and search key is still required for manual acceptance.

## Findings in the card editor

Completed checks retain their report snapshots in the card editor for the current
session, including successful per-card results from a deck check. Correctness and
completeness are shown independently. A bounded panel keeps claims, explanations,
suggested adjustments and source references visible while editing. Wider windows
place it beside the source/preview; narrow windows stack it below.

Editing front/back text or card kind marks the report as referring to earlier
content. A new successful check replaces that mode's result; a failed attempt
keeps the previous report available. Dismissing a report hides that mode's panel
without changing content or follow-up tags. The session retains at most 48
individual card/draft contexts and displays a notice when older entries are
released. Findings from the latest deck check remain available separately until
a new deck check starts, even after closing its result dialog. Reports do not
automatically mark a claim resolved or certify an edit as correct.
