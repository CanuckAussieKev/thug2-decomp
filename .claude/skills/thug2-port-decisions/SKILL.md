---
name: thug2-port-decisions
description: THUG2 decomp - the user decides what a port keeps, replaces or leaves out. Use before writing, changing, briefing or merging ANY code that makes a port (a level converter, the pipeline, a career, the engine's ported-career paths) differ from its source game - substituting THUG2's script / model / sound / behaviour for the source's, dropping, deferring or hiding a source object / statement / script, a "simplified" or "for now" version, a stand-in, a THUGPRO edit applied outside net games - and when a report traces a symptom to such a choice. Covers what counts as a decision, asking first, the register (docs/port-decisions.md), and the merge check.
---

# The user decides what a port differs in

A port reproduces its source game: its own scripts, models, sounds, animations, behaviour and every object it had.
Where the port does anything else, that is a DECISION, and decisions belong to the user. An agent or the lead that
makes one silently - "so the cars move", "for now", "simpler", "THUG2's does the same thing", "not there at the start" -
has made the user's call for them. Every such choice found later (THPS3's cars running THUG2's generic car script,
Burn's later cars left out) cost a bug report and a round to undo.

## What counts as a decision
- **Substitution:** a THUG2 (or THUGPRO, or another game's) script, model, sound, animation, font, texture, camera,
  physics value or engine path used where the source game had its own.
- **Leaving out:** a source object, node, statement, script, sound, goal, ped, vehicle or file not ported, ported
  disabled, ported hidden, or created later than the source created it.
- **Approximation:** a "close enough" version - a generic stand-in, a merged behaviour, a constant picked by eye, a
  timer, a re-ordering.
- **Scope:** a rule applied in modes the user didn't choose (a THUGPRO edit in career / free skate, a career rule in
  net games).

Not decisions: facts about the source game recorded as data (a format, a command's meaning from its exe), and
behaviour the user already decided (memory / the register says so - cite it).

## Before you make one
1. Look for the source game's own way first (its data, its exe). Most "we can't" turn out to be "we didn't look".
2. If the port truly can't do what the source did (THUG2 lacks the engine feature and building it is out of scope),
   STOP and ask the user (the lead asks; an agent reports it as a question, it does not choose). Say what the source
   does, what the options are, what each costs, and your recommendation.
3. Only an answer from the user makes it a decision. Record it in the register.

## The register: docs/port-decisions.md
One row per decision: what the port does differently, where (repo / file / function), how many objects it touches
(from an audit, all levels), why, and who decided it and when ("user, 2026-12-13"; "undecided" for an inherited one).
Code that carries a decision names its row (`// port decision D-12`). A row marked undecided is the next question for
the user, not a licence.

## Merge check (lead, every round)
- Read the round's write-up for any of the words above (stand-in, generic, replaced, left out, skipped, for now,
  simplified, approximated, not ported, deferred, THUG2's own) and the diff for new substitutions / drops.
- Each one must be a register row decided by the user, or it goes back as a question to the user before merging.
- Agent briefs say: "Don't decide what the port keeps or replaces - report any such choice as a question (skill
  thug2-port-decisions)."
