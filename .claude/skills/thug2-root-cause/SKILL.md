---
name: thug2-root-cause
description: THUG2 decomp - fixing a bug by its root cause, never by a special case. Use before fixing ANY reported bug or symptom (a goal that doesn't work, an object that doesn't move / animate / appear, a sound, a camera, a menu item, a crash), before handing a fix to someone else, and before accepting or merging a fix. Covers what counts as a special case, finding the shared mechanism, auditing every instance, deriving the rule from the source data, the diff check for name literals, allowed exceptions, and what the write-up must show.
---

# Root causes, not special cases

A reported symptom is a sample of a bug class. Fix the class. A fix that makes the reported goal / object / level work
while the mechanism that broke it stays broken for everything else is a special case, and it is not accepted - even
when it is small, even when it is "for now". Time and again in the ported careers, an earlier special case turned out
to have hidden the same bug in dozens of other places: objects that lost their scripts, paths, links or commands
because only the reported ones had been handled.

## What a special case is
Any decision keyed on an identity instead of on what the data says:
- a name, checksum or regex on a name: `if (name === "TRG_IntroPed")`, `/^trg_car/i`, an allow-list or deny-list of
  scripts, nodes, goals, models, sounds;
- a level, goal, career or game: `if (level === "sch")`, a per-goal branch, a per-career flag set by hand;
- a kind handled because it was reported, while siblings of that kind aren't (only waypoint links kept, only
  vehicles' spawn scripts brought, only one sound path throttled);
- a one-off fix-up: a hand edit of one node, a constant tuned until one screenshot looks right, a "re-apply every
  frame" catch-up, a timer that hides a race.

A table is not automatically a special case. A table that RECORDS FACTS about the source game (a format's field sizes,
an engine command's meaning, a capability such as "THPS4 had no walking") is data. A table that SELECTS WHICH THINGS
get correct behaviour is a special case.

## The procedure (in this order)
1. **Reproduce the mechanism, not the symptom.** Trace the reported case to the exact point it breaks: the dropped
   statement, the missing link, the command with the wrong meaning, the engine path that differs. Name it in one
   sentence: "the career drops X when Y".
2. **Ask why the rest isn't broken.** Find every place the same decision is made. Usually the reported thing fell
   outside a special case that covers its siblings - that special case is the bug.
3. **Count the class.** Write (or reuse) an audit over ALL the source data: every level of the game, career and free
   skate, and the other ported games the same code serves (THPS2, THPS3, THPS4, THUG1, ...). Count before: how many
   nodes / scripts / links / commands / sounds hit the same mechanism. The reported case is one row of that count.
   Keep the audit as a tool or a test, not a throwaway.
4. **Derive the rule from the source game.** The rule says what the source game's data or engine does ("a node keeps
   every link the source node has", "a script runs where the source game ran it", "a career whose game had no walking
   can't walk"). It names no object, level or goal. When the source game's behaviour needs knowing, read its data or
   its executable - never guess from the symptom.
5. **Replace, don't add.** If an existing special case covered part of the class, delete it: the rule covers it now.
   A fix that adds a rule beside the old list is half done.
6. **Count after.** Rerun the audit; the class count drops to zero or to the documented exceptions. List every changed
   thing - whoever tests checks the list, not just the reported case.
7. **Prove the reported case** in a game run when it can only be seen there (one symptom, with logging), otherwise from
   the converted output.

## The diff check (before every commit)
Search the diff for new identity keys and justify or remove each:
```
git diff -U0 | grep -E '^\+' | grep -nE '"(TRG_|trg_|G_|Ped_|ProSet|[A-Z][a-z]+_[A-Z])|\b(alc|sch|cnv|hof|jnk|kon|lon|sf2|zoo)\b|level ?===|name ?===|checksum\("|new Set\(\[|= \[\s*"'
```
Run it in every repo the change touches (the converters, the pipeline, this one). Every hit is either data about the
source game (a fact, with its source: the file, the script, the executable's address) or a special case to remove.
Tests may name concrete objects; code may not.

## Allowed exceptions
Only a real difference between the engines that no rule can bridge (THUG2 can't run a command the source game's engine
had; a THUG2 system replaces the source game's). Each one is itself found by a rule (the class of commands THUG2 lacks,
not one command), written up with its count and why, and listed for whoever tests. "It was simpler", "only this goal
uses it" and "to keep network games the same" are not exceptions: the last is a project decision, raised as a question,
not settled inside a fix.

## Handing off and accepting fixes
- A task for someone else names the suspected mechanism (not just the symptom), asks for the before/after class count
  and the special-case inventory, and points to this skill.
- Before merging: run the diff check over the change. A fix of the reported case without a class count goes back. A
  "left as special cases" list is the next task, not the backlog.
- A new report of a class already fixed means the earlier rule missed paths: find which, don't add the new case.

## What the write-up shows
The mechanism in one sentence; the special cases found (each: what it decided, removed or kept as an exception and
why); the rule; the before/after counts over all levels; every changed object / script; the reported case's proof;
what to check in the game; what was not run.
