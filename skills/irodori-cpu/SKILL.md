---
name: irodori-cpu
description: Speak Japanese text aloud with irodori-cpu, which runs Irodori-TTS v5 on the CPU alone, on a Linux x86-64 machine without a GPU such as Muse's VM. Covers installing or updating it, making a voice file from a recording, designing a voice in words and keeping it, reading a sentence or a long text into a WAVE file, and the way of speaking. Use when asked to read text aloud, make speech or narration, speak in the voice of a recording, make or choose a voice, or install irodori-cpu (読み上げて、音声にして、ナレーション、この声で話して、声を作って、声の候補、音声合成、irodori-cpu を入れて). Not for working on irodori-cpu's own code or releases, transcription, or music.
---

# Speaking with irodori-cpu

irodori-cpu turns Japanese text into a WAVE file, in the voice of a recording or in a voice the model picks. It runs on
the CPU alone and needs about 3 GiB of memory; run one irodori-cpu process at a time.

## 1. Install it, or find it

Check every time you start, because a replaced VM loses what was installed outside the home folder:

```sh
IRODORI=$HOME/.local/bin/irodori-cpu
[ -x "$IRODORI" ] || curl -fsSL https://raw.githubusercontent.com/nyosegawa/irodori-cpu/main/install.sh | sh
"$IRODORI" --version
```

Call it by that full path: `~/.local/bin` is often not on the PATH of the shell an agent runs. `"$IRODORI" update`
installs a newer release.

On Muse, only `/home/hatch` survives a replaced VM. Write the voice files and the speech under it, at the path the user
names or else `/home/hatch/out.wav` (`/home/hatch/out-2.wav` and on, so that nothing is overwritten). If `$HOME` is not
under `/home/hatch`, also run `export SPEECH_MODEL_DIR=/home/hatch/irodori-models` before each command, so that the
model (1.65 GB) is not fetched again.

## 2. Choose the model

| Model | Use it for |
|---|---|
| `irodori-tts-v5-mf` | almost everything: fast (4 steps), a recording's voice or `none`, a way of speaking (`--instructions`) |
| `irodori-tts-v5` | a voice described in words (`--voice none --voice-caption "..."`); several times slower |

The first command that names a model fetches it, which takes a few minutes; `"$IRODORI" pull irodori-tts-v5-mf` does it
ahead.

## 3. The voice

Choose by what the user gave, and never assume a file the user did not give:

| The user gave | Use |
|---|---|
| nothing about the voice | `irodori-tts-v5-mf --voice none`: the model picks a voice |
| a recording (attached, or a path they named) | a voice file made from it, as below |
| a voice in words (「落ち着いた低い男性の声で」) | for one sentence, `irodori-tts-v5 --voice none --voice-caption "落ち着いた低い男性の声"`; for more, make the voice (step 4) |
| a voice file (`.voice.gguf`) | it, as it is |

An attached file is wherever the chat put it; use the path it gives, and if you cannot find the file, ask for it rather
than speaking in another voice. A caption or `none` does not fix a voice: each request draws one again, so the same
words or seed can sound like another person in another sentence. Before more than a sentence without a voice file, say
so, and offer to make the voice first (step 4).

- **From a recording.** `"$IRODORI" voice REC.wav VOICE.voice.gguf`. The recording is a WAVE file of one person
  speaking clearly, without music or other voices, up to 120 s. Convert another format first if ffmpeg is there
  (`ffmpeg -i rec.m4a -ac 1 rec.wav`); otherwise ask the user for a WAVE file.
- **Consent.** Use only the user's own voice, or a voice whose speaker agreed. Irodori-TTS's license forbids imitating a
  person without their consent and making speech meant to mislead; decline such a request.

## 4. Making a voice to keep

A voice described in words needs `irodori-tts-v5`, which is several times slower than `irodori-tts-v5-mf` and draws
the voice again for every request. So design the voice with v5 once, keep it in a voice file, and speak with MF and the
voice file from then on.

1. **Words.** Two to four plain traits: 「落ち着いた低い男性の声」「明るく若い女性の声」.
2. **Candidates.** Run `scripts/candidates.py` (beside this file). It speaks one text in five voices, a seed each,
   with one worker, so the model is loaded once:

   ```sh
   python3 <this skill>/scripts/candidates.py /home/hatch/voices/calm-male --caption "落ち着いた低い男性の声" \
     -- --threads 2 --precision int8
   ```

   The default text goes from sad to glad, so that each candidate is heard in both; it makes 12 s of speech. On Muse a
   candidate takes a minute or more, and the first run also fetches `irodori-tts-v5` (1.66 GB); say so before
   starting. Without `--caption` it
   makes candidates of the model's own voices with `irodori-tts-v5-mf`, faster.
3. **The user chooses.** You cannot hear them. Give the user the files, ask which they like and what they like about
   it, and write that down beside the files. If none fits, change the words or run again with `--seeds 6,7,8,9,10`.
4. **Keep it.** `"$IRODORI" voice /home/hatch/voices/calm-male/candidate-3.wav /home/hatch/voices/calm-male.voice.gguf`.
   The voice file is small (tens of kilobytes); it and its words are all that is needed to speak in it again, here or elsewhere.
5. **Use it.** From now on, `irodori-tts-v5-mf --voice /home/hatch/voices/calm-male.voice.gguf` (steps 5 and 6). To
   check it, speak one glad and one sad sentence and let the user hear that the voice stays the same.

## 5. A sentence or a short text

```sh
"$IRODORI" say irodori-tts-v5-mf --voice none --threads 2 --precision int8 \
  --text "今日はいい天気ですね。" -o /home/hatch/out.wav
```

With a recording's voice, `--voice /home/hatch/me.voice.gguf` in place of `--voice none`.

- On Muse's VM give `--threads 2` and `--precision int8`: it has 4 vCPUs but runs only about 1.5 of them, and more
  threads run slower. Elsewhere, leave `--threads` out and use `--precision int8` for speed.
- `--instructions "明るく元気な話し方"` sets the way of speaking, `--speed 1.2` the pace, `--seed N` the take.
  v5's tags go into the text: `[笑い]明日は晴れです。`
- One request speaks at most 60 s of speech.
- Each `say` loads the model again: on Muse about 2 s when the file was read recently, and about 6 s from disk. For
  more than one sentence in one go, use step 6,
  which loads it once.
- `say` prints the seconds of speech it made; tell the user where the file is and how long it is.

## 6. A long text

Run `scripts/read-aloud.py` (beside this file); it reads the text a sentence at a time with one worker and writes one
WAVE file with pauses between sentences and paragraphs:

```sh
python3 <this skill>/scripts/read-aloud.py /home/hatch/text.txt /home/hatch/out.wav --voice /home/hatch/me.voice.gguf \
  -- --threads 2 --precision int8
```

Without a voice file, leave `--voice` out (it is `none`) and add `--seed 1` after `--`, so that every sentence is
spoken from the same seed; a voice file keeps the voice steadier.

Options after `--` apply to every sentence (`--instructions`, `--speed`, `--seed`). It splits a sentence that is too
long at its commas. Run it in the foreground and wait: on Muse a process left in the background may stop when you end
your turn. If it stops, run the same command again; it keeps each sentence's speech in `out.wav.parts/` and speaks only
what is missing.

## 7. When the reading is wrong

- A word read wrongly: write it in hiragana or katakana in the text and speak it again.
- `unsupported` naming `voice_caption`: `irodori-tts-v5-mf` was not trained with voice captions and never takes
  them; use `irodori-tts-v5`, or make the voice (step 4).
- `out_of_range` naming the length: the text is too long for one request; split it, or use step 6.
- An error that the CPU lacks AVX512_BF16 or AVX512_VNNI: leave `--precision` out.
- The process is killed: another process took the memory; run one at a time, and `--precision int8` uses less.
