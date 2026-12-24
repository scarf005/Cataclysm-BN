#!/usr/bin/env -S deno run --allow-read --allow-run=git

/**
 * @module
 *
 * Reports new Lua functions with three or more parameters and exits 1 if it finds one.
 * Such a function takes named options instead: `cry(monster, { moves = 200, volume = "100 dB" })`.
 * Functions that the staged changes do not touch are not reported. `...` does not count.
 * Also reports new calls of `gapi.get_all_monsters` in the scripts of the game.
 *
 * Usage: `check_lua_params.ts`. It checks the staged changes.
 */

import { addedLines } from "./check_test_data_ids.ts"

const MAX_PARAMS = 2

/** Blanks out comments and strings, and keeps every line break. */
const codeOnly = (text: string): string =>
  text.replace(
    /--\[(=*)\[[\s\S]*?\]\1\]|\[(=*)\[[\s\S]*?\]\2\]|--.*|"(?:\\[\s\S]|[^"\\\n])*"|'(?:\\[\s\S]|[^'\\\n])*'/g,
    (match) => match.replace(/[^\n]/g, " "),
  )

/** Returns one message per function whose head has more than two parameters and touches an added line. */
export const findLongParams = (
  { file, text, added }: { file: string; text: string; added: Set<number> },
): string[] => {
  const code = codeOnly(text)
  const lineAt = (index: number) => code.slice(0, index).split("\n").length
  return [...code.matchAll(/\bfunction\b\s*[\w.:]*\s*\(([^)]*)\)/g)].flatMap((match) => {
    const params = match[1].split(",").map((name) => name.trim())
      .filter((name) => name !== "" && name !== "...")
    if (params.length <= MAX_PARAMS) return []
    const first = lineAt(match.index)
    const last = lineAt(match.index + match[0].length)
    const touched = Array.from({ length: last - first + 1 }, (_, i) => first + i)
      .some((line) => added.has(line))
    return touched
      ? [`${file}:${first}: ${params.length} parameters (${params.join(", ")}). Use named options.`]
      : []
  })
}

/** Returns one message per line that loops over every monster instead of letting the engine select. */
export const findMonsterLoops = (
  lines: { file: string; line: number; text: string }[],
): string[] =>
  lines
    .filter(({ file, text }) =>
      file.startsWith("data/json/lua/") && codeOnly(text).includes("gapi.get_all_monsters")
    )
    .map(({ file, line }) => `${file}:${line}: Select monsters with gapi.get_monsters_if.`)

if (import.meta.main) {
  const git = async (...args: string[]): Promise<string> => {
    const result = await new Deno.Command("git", { args }).output()
    if (!result.success) throw new Error(new TextDecoder().decode(result.stderr))
    return new TextDecoder().decode(result.stdout)
  }
  // A merge commit brings in lines that other commits added. Do not check them again.
  const merge = new Deno.Command("git", { args: ["rev-parse", "-q", "--verify", "MERGE_HEAD"] })
  if ((await merge.output()).success) Deno.exit(0)
  const diff = await git(
    ...["diff", "--cached", "-U0", "--diff-filter=d", "--no-color", "--no-ext-diff"],
    ...["--src-prefix=a/", "--dst-prefix=b/", "--", "*.lua"],
  )
  const errors = findMonsterLoops(addedLines(diff))
  for (const [file, lines] of Map.groupBy(addedLines(diff), ({ file }) => file)) {
    const added = new Set(lines.map(({ line }) => line))
    errors.push(...findLongParams({ file, text: await git("show", `:${file}`), added }))
  }
  errors.forEach((error) => console.error(error))
  Deno.exit(errors.length ? 1 : 0)
}
