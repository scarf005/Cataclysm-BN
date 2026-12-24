---
title: Luaスクリプトの例
---

## 調べる動作ができるか確認する

ジャンプのようなキーは、動作できるマスを強調表示します。`game.examine_checks` に同じ名前で登録した関数がそれを判定します。
関数は `user` と `pos` を受け取って `bool` を返します。状態を変えたり、メッセージを出したりしてはいけません。

```lua
local can_jump = game.examine_checks["jump_over_tile"]
game.examine_checks["jump_over_tile"] = function(params)
    return params.user:get_stamina() > 5000 and can_jump(params)
end
```

`game.examine_functions` の関数はこの確認とは別に実行されるため、同じ条件を自分で確認する必要があります。

## モンスターの特殊攻撃

モンスターの特殊攻撃を Lua 関数で作成できます。`game.monster_attack_functions` に攻撃の ID で登録します。

| コールバック | params のフィールド | 戻り値 |
| ------------ | ------------------- | ------ |
| (単一)       | `monster`           | `bool` |

関数は `preload.lua` で登録します。ゲームはすべての `preload.lua` を実行した後、JSON を読み込む前にこのテーブルを読み取ります。
`main.lua` で追加した項目は反映されません。

モンスターの JSON では、`special_attacks` に攻撃の ID とクールダウン（ターン数）を指定します。ID に `lua:` は付けません。
`[ "my_squeak", 10 ]` と `{ "id": "my_squeak", "cooldown": 10 }` は同じ意味です。Lua、C++、`monster_attacks.json`
のどこにもない ID を指定すると JSON エラーになります。

```lua
-- preload.lua
game.monster_attack_functions["my_squeak"] = function(params)
    local z = params.monster
    local target = z:attack_target()
    if not target or not z:sees(target) then return false end
    z:mod_moves(-100)
    gapi.add_msg("Squeak!")
    return true
end
```

```json
"special_attacks": [ [ "my_squeak", 10 ] ]
```

ゲームは、クールダウンが終わった攻撃の関数を呼び出します。目標がいるか、攻撃が届くかは、関数か攻撃の[条件](#条件)で確認してください。

- 攻撃した場合は `true` を返します。クールダウンが再び始まり、モンスターはその行動で他の特殊攻撃を行いません。
- 攻撃しなかった場合は `false` を返します。攻撃は使用可能なまま残り、モンスターは同じ行動で他の特殊攻撃を試すことができます。

攻撃しても行動力は自動では減らないため、`z:mod_moves` に負の値を渡します。関数でエラーが起きると、ゲームはエラーを表示し、
クールダウンを再び開始します。

### 条件

`false` を返した攻撃は使用可能なまま残るため、モンスターは行動のたびに再び試します。攻撃に必要な条件を書いておくと、
ゲームが Lua を呼び出さずに確認します。関数を `attack` に、条件を `when` に入れたテーブルを登録します。

```lua
game.monster_attack_functions["my_squeak"] = {
    when = { can_act = true, target_within = 4 },
    attack = function(params)
        params.monster:mod_moves(-100)
        gapi.add_msg("Squeak!")
        return true
    end,
}
```

すべての条件を満たす必要があります。満たさない条件があれば、関数が `false` を返した場合と同じ扱いになります。

| 条件              | 値                | 満たす場合                                                     |
| ----------------- | ----------------- | -------------------------------------------------------------- |
| `friendly`        | `true` か `false` | モンスターがアバターに友好的である（`false` なら友好的でない） |
| `can_act`         | `true`            | 行動力が残っていて、気絶、転倒、クモの巣の状態でない           |
| `armed`           | `true`            | 使う武器を失っていない                                         |
| `with_effect`     | 効果の ID         | この効果がある                                                 |
| `without_effect`  | 効果の ID         | この効果がない                                                 |
| `avatar_within`   | 整数              | アバターがこのタイル数以内にいる                               |
| `sees_avatar`     | `true`            | モンスターからアバターが見える                                 |
| `avatar_sees`     | `true`            | アバターからモンスターが見える                                 |
| `has_target`      | `true`            | 見えている敵対的な目標がいる                                   |
| `target_within`   | 整数              | 目標がこのタイル数以内にいる                                   |
| `target_adjacent` | `true`            | 目標が同じ階の隣にいる                                         |
| `target_in_reach` | `true`            | 目標が隣にいるか、開いた空間を通じて真上か真下にいる           |
| `clear_shot`      | 整数              | 目標がこのタイル数以内にいて、間に固い障害物がない             |
| `one_in`          | 整数              | この数分の 1 の確率で満たす                                    |

目標に関する条件は目標がいなければ満たされないため、`has_target` を併記する必要はありません。ゲームは読み込み時にテーブルを
一度だけ読み取ります。未知の条件や誤った値があるとエラーになり、その攻撃は登録されません。

`when` にはこのようなテーブルのリストも書けます。その場合は、どれか一つのテーブルの条件がすべて満たされれば十分です。

```lua
when = { { with_effect = "shrieking" }, { one_in = 20 } }
```

### 攻撃の置き換え

ゲーム本体の Lua による攻撃は `data/json/lua/monster_attacks.lua` と `data/json/lua/monster_attacks/` にあります。MOD が同じ ID で関数を登録すると、その ID
を使うすべてのモンスターの攻撃が置き換わります。元の関数を呼び出すこともできます。

```lua
local dance = game.monster_attack_functions["DANCE"]
game.monster_attack_functions["DANCE"] = function(params)
    gapi.add_msg("音楽が始まります。")
    return dance(params)
end
```

元の値がテーブルの場合は、その `attack` を呼び出し、`when` をそのまま渡します。

このテーブルにあるのは Lua で書かれた攻撃だけです。`SMASH` のようにまだ C++ にある攻撃も同じ ID で登録して置き換えられますが、
元の値は `nil` です。

## アイテムの使用

`game.iuse_functions[id]` には関数、または次のテーブルを入れます。JSON の `use_action` がこの `id` を使います。

| コールバック | params のフィールド              |
| ------------ | -------------------------------- |
| `use`        | `user`, `item`, `pos`, `options` |
| `can_use`    | `user`, `item`, `pos`, `options` |
| `on_tick`    | `user`, `item`, `pos`, `options` |
| `info`       | `item`, `options`                |
| `get_name`   | `options`                        |

`use` は、その使用で消費するチャージ数を `int` で返します。`can_use` は `bool` を返し、`false` の後にプレイヤーへ
表示する理由も返せます。

`on_tick` は、導火線が燃えている間のように、この使用を持つアイテムが作動している毎ターンに実行され、何も返しません。
同じアイテムタイプに `game.istate_functions` の `on_tick` があれば、代わりにそちらが実行されます。

`info` は、アイテムの説明に加える 1 行、または行のリストを返します。各行は `text` と、必要に応じて `category`、`value`、
`format`、`decimal`、`newline`、`lower_is_better` を持つテーブルです。

`get_name` は、メニューに表示する名前を返します。何も返さなければ通常の名前になります。アイテムの作動中だけ実行する
使用には、テーブルに `activatable = false` を入れてください。プレイヤーは選べなくなります。

### JSON のオプション

アイテムは JSON で使用にオプションを渡せます。受け取るには `read` を登録します。`read` は JSON の読み込み時に一度だけ
オプションのテーブルを受け取り、新しいテーブルを返します。ほかのコールバックはそれを `params.options` として受け取ります。
デフォルト値を補い、単位付きの文字列を `TimeDuration.parse` と `Mass.parse` で変換する場所です。

この使用が知っているオプションを、すべて JSON と同じ名前で返してください。返したテーブルにないオプションは、ファイルと
行番号を付けて不明なオプションとして報告されます。`read` のない使用はオプションを受け取りません。`read` でエラーが起きると
読み込みが止まります。

`read` は JSON をすべて読み込む前に実行されるため、ある id が存在するかどうかは分かりません。その確認は `check` に登録します。
`check` は読み込みの後にアイテムの種類ごとに一度実行され、`ItypeRaw` の `type` と `options` を受け取り、間違いを文章で返すか、
何も返しません。

```lua
game.iuse_functions["my_lamp"] = {
    read = function(options)
        return { duration = TimeDuration.parse(options.duration or "5 minutes") }
    end,
    use = function(params)
        gdebug.log_info(params.options.duration:to_seconds())
        return 0
    end,
}
```

```json
"use_action": { "type": "my_lamp", "duration": "1 h 30 m" }
```

`copy-from` で作ったアイテムは元のオプションを持ちます。オプションはアイテムタイプに属するので、変更しないでください。
ほかのアイテムタイプのオプションは `ItypeRaw:get_use_options(action)`、使用の説明の行は `Item:get_use_info(action)` で読みます。

[すべての例（英語）](../../../en/mod/lua/cookbook.md)

## ゲーム実行中の Lua の再読み込み

Lua ファイルを編集した後、`Reload Lua Code` に割り当てたキーを押すか、Lua コンソールで `gdebug.reload_lua_code()` を実行します。
ゲームはすべての MOD の `preload.lua` と `main.lua` を再び実行し、それらが `require` するファイルもディスクから読み直します。
すでに存在するアイテム、モンスター、罠、家具と進行中の行動も新しい関数を使います。

ファイルにエラーがあると、ゲームはエラーを表示し、以前のコードをすべてそのまま使います。

そのまま残るもの:

- `game.mod_storage` の値。`preload.lua` が設定する値は、ワールドにまだ値がないときだけ使われます。
- `game.mod_runtime` の値のうち、スクリプトが再び設定しないもの。
- フックは一度ずつ実行されます。ゲームの途中でコールバックが追加したフックも残ります。

再起動が必要なもの。ゲームは該当するコールバックの名前をメッセージで知らせます。

- `game.iuse_functions` のように JSON が参照するテーブルに追加した新しい名前や、`can_use` などの新しいフィールド。
- 削除したコールバックや、関数からテーブルに変えたコールバック。再起動するまで以前のコードが実行されます。

メッセージなしで再起動が必要なもの: JSON ファイルと `read` が作ったオプション、`finalize.lua`、コールバックのテーブルにある関数以外の値。
再読み込みでは `on_game_load` フックは実行されません。
