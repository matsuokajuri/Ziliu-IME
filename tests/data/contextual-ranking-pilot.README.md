# Contextual ranking pilot v1

This is an authored, synthetic **development diagnostic**, not a representative benchmark or a frozen final acceptance set. Codex authored these short examples for this repository on 2026-09-23; no personal typing history, web corpus, or external dictionary text was copied into this file. These examples are first-party test fixtures under the repository license.

- 60 cases: 51 contextual cases (17 intended continuations across 8 phonetic groups, each with full/prefix/initials variants), 6 empty-context controls, 3 misleading-context controls.
- `expected` lists intended continuations for recall diagnostics. These are not exhaustive semantic ground truth; another continuation can be reasonable. Empty lists are deliberate neutral controls, excluded from target-accuracy denominators.
- `form` describes the constructed keystroke variant, not a proven Rime match type. In particular `fa`, `fang`, `yx`, etc. have multiple possible interpretations. Nothing forces Rime to expand a key sequence into a particular full spelling.
- The same input occurs under different contexts on purpose. A context-free Rime baseline should return the same candidate list with pristine isolated state. These are correlated cases, not 60 independent observations.
- Rime receives only `input`, one ASCII key at a time; `context` is reserved for offline rerankers. No text is selected/committed and no actual user's Rime data is read.
- Freeze the input file SHA before viewing outputs. Do not change expected answers to match the engine. Future variants of a group must remain in the same train/test partition; this pilot must not become a final holdout after development has used it.

## Predeclared checks and budget

- One isolated deployment, up to 200 candidates per case, plus one clean rerun for repeatability. Record whether enumeration was truncated; missing within 200 does not prove absence from the entire dictionary.
- Report exact-string target recall at 1/5/45/200 by form, the raw source index of each target, input/preedit, non-Han candidates and duplicates. No deduplication, arbitrary score-as-frequency, or hidden removal of failed cases.
- Compare the original order with one deliberately cheap baseline: stable descending count of distinct Han characters shared between context and candidate. Empty context preserves original order. This is a weak lexical-overlap comparator, not a trained model or recommended product policy; it never reads `expected`.
- Report beneficial/harmful top-1 changes and neutral-control churn. Misleading contexts specifically test the failure of copying earlier topic words. Do not tune this comparator on the pilot.
- Record deployment/probe wall time separately. Diagnostic API timings are not TIP-to-candidate latency and cannot establish a product latency pass.
- Teacher comparison requires a verified local 5–10B model/runtime; do not download or substitute an unverified larger model just to fill the result table. If unavailable, record NOT RUN and finish the candidate baseline.
- Local precheck found `gemma4:latest`, digest `c6eb396dbd5992bbe3f5cdb947e8bbc0ee413d7c17e2beaae69f5d569cf982eb`, reporting 7,996,157,674 parameters / Q4_K_M through Ollama 0.21.0. Use this existing model for the pilot only, not an implicit choice of distillation teacher or a claim of verified training-data provenance. No model was downloaded. Licensing/provenance review for distribution remains separate.
- Teacher receives context, raw keys, and all enumerated candidates (up to 200) with source indices, never expected labels or diagnostic case categories. It chooses one index or abstains; this is a top-1 promotion experiment, not a complete ranking or probability calibration. Settings: temperature 0, seed 42, thinking disabled, 8192 context tokens, 64 output tokens, four CPU threads, at most 60 requests and a 600-second loop budget (an in-flight request has a 60-second timeout). No prompt tuning/retries based on pilot answers. Save raw responses and malformed-output failures.
- Temporary serving is loopback-only, cloud disabled, existing blob pruning disabled, with model unload and owned process-tree cleanup. GPU acceleration may be used by the existing runtime; teacher latency is never presented as the future CPU student latency.
- Stop if isolation cannot be proven, a required dependency is absent, or the bounded probe fails without an understood local correction. No VM, host IME installation, product code changes, user learning, training, or automatic update work.

## What this pilot can decide

It can identify recall bottlenecks, quantify the rank movement needed on these examples, expose weaknesses of lexical overlap, and prepare reproducible pools for a later teacher experiment. It cannot prove generalization, select student architecture, establish user-dictionary provenance protection, or validate input-box isolation. Those remain separate gates.

## Recorded corrections (not silent fixture changes)

The first valid probe exposed two authored-label mistakes: 公司 is `gongsi`, not `gongshi`; the initials of 反感 are `fg`, not `fa`. The frozen 60-case input and all raw outputs remain unchanged. `contextual-ranking-pilot.annotations.json` records exclusion of these two cases from a separately named **label-reviewed** summary (52 labeled cases plus 6 neutral controls). Raw 54-label counts remain available. No expected word is substituted to match engine output; corrections are not evidence of model improvement.

The first teacher request timed out during cold loading before producing any candidate decision. One bounded startup correction is allowed: explicit empty-prompt model loading with a 120-second timeout, then the unchanged 60-second per-prompt and 600-second loop limits. This does not change prompts or tune against teacher answers. If this retry cannot complete, retain partial evidence and report BLOCKED; do not download/repair/replace the runtime.
