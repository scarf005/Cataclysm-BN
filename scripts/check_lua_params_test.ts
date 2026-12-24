import { assertEquals } from "@std/assert"
import { findLongParams, findMonsterLoops } from "./check_lua_params.ts"

const check = (text: string, lines?: number[]) =>
  findLongParams({
    file: "a.lua",
    text,
    added: new Set(lines ?? text.split("\n").map((_, i) => i + 1)),
  })

Deno.test("findLongParams reports every way to write a function", () => {
  assertEquals(
    check([
      "local function cry(z, moves, volume) end",
      "function common.hurt(z, part, amount) end",
      "local tire = function(user, moves, seconds) end",
      "each(items, function(a, b, c) end)",
    ].join("\n")),
    [
      "a.lua:1: 3 parameters (z, moves, volume). Use named options.",
      "a.lua:2: 3 parameters (z, part, amount). Use named options.",
      "a.lua:3: 3 parameters (user, moves, seconds). Use named options.",
      "a.lua:4: 3 parameters (a, b, c). Use named options.",
    ],
  )
})

Deno.test("findLongParams allows two parameters and more values in `...`", () => {
  assertEquals(
    check("local tire = function(user, opts) end\nlocal fill = function(text, a, ...) end"),
    [],
  )
})

Deno.test("findLongParams ignores comments and strings", () => {
  assertEquals(
    check("-- function(a, b, c)\nlocal s = 'function(a, b, c)'\n--[[\nfunction(a, b, c)\n]]"),
    [],
  )
})

Deno.test("findLongParams checks only touched functions, on any line of the head", () => {
  const text = "function old(a, b, c) end\nfunction new(\n  a,\n  b,\n  c\n) end"
  assertEquals(check(text, [4]), ["a.lua:2: 3 parameters (a, b, c). Use named options."])
  assertEquals(check(text, [7]), [])
})

Deno.test("findMonsterLoops reports only calls in the scripts of the game", () => {
  const text = "for _, m in ipairs(gapi.get_all_monsters()) do"
  assertEquals(findMonsterLoops([{ file: "data/json/lua/a.lua", line: 3, text }]), [
    "data/json/lua/a.lua:3: Select monsters with gapi.get_monsters_if.",
  ])
  assertEquals(findMonsterLoops([{ file: "data/mods/a.lua", line: 3, text }]), [])
  assertEquals(findMonsterLoops([{ file: "data/json/lua/a.lua", line: 3, text: `-- ${text}` }]), [])
})
