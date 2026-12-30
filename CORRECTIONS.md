# X4C Study OS v12.16F

Local correction based on itsbrian02-lang/x4c-study-os b4244288487955fe0dedf497265f6e0622dc7539 (v12.16). F marks this local variant. The original firmware identifies CrossPoint a7821a29, the upstream base used by both reviewed releases. Its specific Study OS revision is unknown.

## What changed

1. Both timed and regular four-choice questions require three distinct alternatives. Empty answers and undersized pools produce a message. True/False only needs one alternative.
2. The timer checks expiration on idle and before accepting an answer. The e-ink display updates every five seconds. At expiration, unanswered questions count against the score and join the review list.
3. Study Due + New keeps the existing v12.16 due-date and daily limits. From the open deck, press Side Down twice and select Study All to practice without scheduling changes. Offline New Day appears when the study clock is unavailable.
4. Undo keeps the v12.16 summary counter fix. A one-grade record restores the schedule and queue without overwriting unrelated flags. If saving an undo fails, the original grade is replayed in memory.
5. Reset writes and checks an empty history before retiring the old backup. A remaining backup triggers a warning. Save failures report errors and revert unsaved settings. Reset still clears the selected deck's progress, so keep an SD backup.
6. Diagnostics display the local version, Sleep Art uses the available slot count, and study prompts point to real controls. The accompanying EPUB is updated.
7. The exam samples at most 15 indices and a quiz at most 20. Undo state stays within 64 bytes in the host tests. Review statistics no longer rescan the deck after each individual grade. The full study queue and review store still grow with deck size.

## Build and verification

This source package requires the pinned CrossPoint source and dependencies. The included .github/workflows/build.yml fetches them on Ubuntu, runs the repository checks, builds the x4c target and enforces RAM and flash limits. Use the workflow from the corrected branch. The expected artifact is inkcards-x4c-firmware containing firmware.bin. Do not flash this source ZIP or the patch.

Local checks passed for patch application on the pinned base, manifest integrity, deck verification, EPUB XML, core properties and fuzzing, storage fault injection, games and the CSV stress deck. C++ suites ran as WebAssembly with assertions enabled. An extra simulated test exercised the actual question generation and timeout methods, including duplicate hints, insufficient choices, skipped questions and millisecond rollover. No physical device was used. Windows Application Control blocked the local PlatformIO build at the fatfs wrapper import. A complete target build and physical checks remain necessary.

## Device acceptance checklist

* Back up the SD card and keep the original working firmware separately. Confirm the target is Xteink X4 Classic before any installation.
* Use a disposable deck. Confirm the daily cap survives reopening and that Study All leaves due counts unchanged. Undo a Good grade and replace it with Again. Confirm the summary counts only the final grade.
* Check all four answer keys, let the exam expire while idle and review the unanswered cards. Check timer legibility and e-ink ghosting.
* Test reset with a disposable deck and reopen after reboot. Check low-battery and read-only save failures using a test card. Do not interrupt writes on a card containing your only copy of study history.
* Compare grade latency and available heap on small and large decks. Check screen layout, sleep/wake, books, reading statistics and the manual before using the build daily.
