# アクティビティ

アクティビティは、中断でき、種類によっては再開もできる長い行動です。アバターやNPCは、1ターンより長くかかる作業をしながら、モンスターの出現や負傷などの出来事に反応できます。

## 新しいアクティビティの追加

1. `player_activities.jsonc`: そのアクティビティ全体に適用するプロパティを定義します。

2. `activity_actor.h`: 状態を保持し、ターンを処理する `activity_actor` のサブクラスを作成します(例:
   move_items_activity_actor)。

3. `activity_actor.cpp`: 新しいアクターに必要な `start`、`do_turn`、`finish` 関数とシリアライズ関数を定義します。
   デシリアライズ関数は `activity_actor.cpp` の末尾付近にある `deserialize_functions` マップに追加します。
   キャンセルや中断のときに復元が必要な複雑な状態を変更する場合は、`canceled` 関数も定義します。

4. 再開できるアクティビティの場合は `activity_actor::can_resume_with_internal` を `override` します。

5. アクターを作成して `player_activity` のコンストラクターに渡します。作成したアクティビティは
   `Character::assign_activity` でキャラクターに割り当てて開始します。

## Luaによるアクティビティ

Luaスクリプトは、`game.activity_functions[id]` に登録したコールバックを付けて、任意のアクティビティを割り当てられます。

```lua
game.activity_functions["MY_ACTIVITY_FINISH"] = function(params)
  -- params.user, params.activity, params.name, params.pos, params.data
end

who:assign_lua_activity({
  type = ActivityTypeId.new("ACT_WASH_SELF"),
  duration = TimeDuration.from_minutes(5),
  on_finish = "MY_ACTIVITY_FINISH",
  on_turn = "MY_ACTIVITY_TURN", -- optional
  pos = target_pos,
  data = { mode = "example" },
})
```

シリアライズできるLuaの状態は `data` に入れます。`pos` は割り当て時にバブル座標で渡し、コールバックには絶対マス座標で渡されます。

アクティビティが扱うアイテムは `targets` に入れます。マップや所持品など、ワールド内に置かれたアイテムでなければなりません。
コールバックでは `params.activity.targets` で読み取ります。すでに存在しないアイテムは含まれません。

使う道具は `tools`、`pos` 以外に必要なマスは `coords`、文字列は `str_values` に入れます。
ターン単位にならない作業では `duration` の代わりに `moves` を使います。

組み込みの解体アクティビティも `targets` から死体を受け取ります。

```lua
who:assign_lua_activity({
  type = ActivityTypeId.new("ACT_BUTCHER"),
  duration = TimeDuration.from_turns(0), -- the activity sets its own duration
  targets = { corpse },
})
```

通常どおり道具を確認し、必要ならプレイヤーに確認を求め、成果物を作成します。`on_finish` は指定しないでください。
組み込みの終了処理を置き換えるため、死体が解体されなくなります。

アクティビティの種類のJSONでも関数を指定できます。開始方法に関係なく実行され、保存したアクティビティもロード後に関数を見つけます。
`assign_lua_activity` に渡したコールバックが優先されます。

```json
{
  "id": "ACT_SHAVE",
  "type": "activity_type",
  "verb": "shaving",
  "on_finish": "SHAVE_FINISH"
}
```

`on_turn` も同じ方法で使います。基本ゲームの関数は `data/json/lua/activities.lua` と
`data/json/lua/activities/` にあります。

アクティビティは `on_finish` の後に終了します。次のアイテムに進む場合など、続けるには
`params.activity.moves_left` に残りの作業量を入れて `true` を返してください。

## JSONプロパティ

- verb: アクティビティを中止するかの確認や、説明文に使う表現です。例: `"verb": "mining"` または
  `"verb": { "ctxt": "instrument", "str": "playing" }`。

- suspendable (true): trueの場合、最初からやり直さずに続けられます。`can_resume_with()` がtrueを返す場合に限ります。

- on_finish, on_turn (なし): 終了時と毎ターンに実行するLua関数の `game.activity_functions` のキーです。

- show_name (false): 進行ウィンドウにアクティビティの名前を表示します。名前が作業対象を表すアクティビティで使います。

- resume_if_same (なし): 中断した作業を最初からではなく続きから行うために一致すべき項目です。`placement`、
  `coords`、`str_values`、`tools` から選びます。道具が存在しなくなった作業は再開しません。省略すると
  `index`、`position`、`name`、`targets` を比較します。

- from_actor (なし): activity actor から Lua に移したアクティビティで使います。古いセーブにある actor の
  フィールド名を指定します。`placement` と `coords` はタイル、`abs_placement` は絶対座標のタイル、`tools` は道具、
  `str_values` は文字列またはアイテム(種類を読み取ります)、`values` は真偽値です。進行状況も読み取ります。

- rooted (false): trueの場合、実行中は反動が減り、植物系の変異者は地面に根を張ります。数分以上かかり、足をまったく動かさずに
  できるアクティビティではtrueにします。

- special (false): 他のアクティビティと異なる特殊なロジックを使います。

- complex_moves(false):
  - falseの場合、速度を計算せず、1ターンに100の行動力を使います。JSONでは `complex_moves` ブロックを省略します。
  - trueの場合、次の要素から速度と行動力を計算します。
    - max_assistants(0): 手伝える他のクリーチャーの最大数です(0~32)。
    - bench(false): 作業台を使えます。
    - light(false): 現在の明るさが速度に影響します。
    - speed(false): クリーチャーの速度が影響します。
    - skills: `skill_name: modifier` の組で指定したスキルが速度に影響します。スキルの影響を受けるものの、製作や建設のように
      実行中に決める必要がある場合は `"skills": true` と書きます。
      - `"skills": true`
      - `"skills": ["fabrication", 5]`
    - stats: `stat_name: modifier` の組で指定した能力値が速度に影響します。能力値の影響を受けるものの、製作や建設のように
      実行中に決める必要がある場合は `"stats": true` と書きます。
      - `"stats": true`
      - `"stats": ["DEX", 5]`
    - qualities: `q_name: modifier` の組で指定した道具の性能が速度に影響します。性能の影響を受けるものの、製作や建設のように
      実行中に決める必要がある場合は `"qualities": true` と書きます。
      - `"qualities": true`
      - `"qualities": ["CUT_FINE", 5]`
    - morale(false): クリーチャーの現在の意欲が速度に影響します。

    ブロック全体の例:
    "complex_moves": {
    "max_assistants": 2,
    "bench": true,
    "light": true,
    "speed": true,
    "stats": true,
    "skills": [ ], - //same as `"skills": true`
    "qualities": [ ["CUT_FINE", "5"] ],
    "morale": true
    }

- morale_blocked(false): クリーチャーの意欲が一定の水準を下回ると実行しません。

- verbose_tooltip(true): 多くの情報を示す拡張進行ウィンドウを使います。

- no_resume (false): 再開できず、常に最初からやり直す必要があります。

- multi_activity(false): 作業がなくなるまで繰り返します。NPCとアバターのゾーンアクティビティに使います。

- bubble_size_effect( none ): 実行中の現実バブルの大きさです。`none` は通常の大きさ、`mobile` は "Mobile Activity
  Bubble Size" オプション(ゾーンアクティビティ、移動)、`idle` は "Idle Activity Bubble Size" オプション
  (睡眠、読書、待機)に従います。`idle` では `time_skip` の既定値がtrueになります。

- time_skip( `bubble_size_effect` が `idle` ならtrue ): trueの場合、スキップ区間で実行できます。スキップ区間では、
  アクティビティ、スタミナ回復、モンスター、NPC、火を毎ターン処理し、空腹、渇き、疲労、治癒、アイテムの経年変化は区間の終わりに
  1回だけ処理します。falseの場合は1ターンずつ実行します。

- refuel_fires( false ): trueの場合、長いアクティビティの間、キャラクターが自動的に火へ燃料を足します。

- auto_needs( false ): trueの場合、長いアクティビティの間、キャラクターが指定のauto_consumeゾーンから自動的に飲食します。

- rest_amount( 0.0 ): HP回復に対する休息の効果です。0.2の場合、実行中に睡眠時の20%のHPを回復します。

- suppress_comfort_lines( false ): falseの場合、rest_amountが0より大きいアクティビティの実行中に、プレイヤーの快適さを示す文を
  表示します。trueの場合は表示しません。

## 終了

アクティビティは次の場合に終了します。

1. `player_activity::set_to_null()` の呼び出し

   早く終わったときや、データの破損、アイテムの消失などの問題が起きたときに呼び出せます。バックログには入りません。

2. `moves_left` <= 0

   この条件が真になると、finish関数があれば呼び出します。finish関数は `set_to_null()` を呼び出す必要があります。
   finish関数がない場合は、activity_actor::do_turnが代わりに `set_to_null()` を呼び出します。

3. `progress.complete()`

   `moves_left` <= 0 とほぼ同じですが、追加の確認を行い、進行システムを使います。

4. `Character::cancel_activity`

   キャンセルすると `activity_actor::finish` は実行されず、結果も得られません。代わりに `activity_actor::canceled` を
   呼び出します。suspendableの場合は、コピーを `Character::backlog` に書き込みます。

## 進行状況

`progress_counter` は、アクティビティの進行状況を追跡するクラスです。

- targets: 処理する対象のキューです。対象の名前、moves_total、moves_leftを保持します。

- moves_total (0): アクティビティ、つまり全作業の完了に必要な行動力の合計です。

- moves_left (): アクティビティ、つまり全作業が完了するまでに残っている行動力です。

- idx (1): 現在処理している作業の番号で、1から数えます。

- total_tasks (0): 完了した作業と待機中の作業を合わせた数です。

## 注意

キャラクターがアクティビティを実行している間、毎ターン `activity_actor::do_turn` を呼び出します。JSONプロパティに応じた処理を行い、
do_turn関数を呼び出します。`moves_left` が0以下ならfinish関数も呼び出します。

MP3プレーヤーで音楽を聴く場合のように、最終的な結果がなく、毎ターン何かを行うアクティビティもあります。音楽を聴くと電池が減り、
意欲が上がります。

実行中や終了時に、_どこで_ 行うか、_どの_ アイテムを使うかなどの情報が必要なら、アクターにデータメンバーを追加します。
セーブとロードの後も続くように、そのデータのシリアライズ関数も追加します。

NPCが実行することもあるため、座標の保存には注意してください。ローカル座標はアバターの位置を基準にするので、必ず絶対座標を使います。

### `activity_actor::start`

キャラクターに割り当てたときに1回だけ呼び出します。時間や速度に基づくアクティビティで
`player_activity::moves_left`/`player_activity::moves_total` を設定するのに便利です。

### `activity_actor::do_turn`

無限ループを防ぐため、次のどちらかを満たす必要があります。

- `do_turn` で `player_activity::progress.moves_left` を減らす。

- `do_turn` でアクティビティを停止する(上の「終了」を参照)。

たとえば `move_items_activity_actor::do_turn` は、キャラクターの現在の行動力で運べるだけのアイテムを運び、対象が残っていなければ
アクティビティを終了します。

### `activity_actor::finish`

アクティビティが完了したとき(`moves_left` <= 0)に呼び出します。必ず `player_activity::set_to_null()` を呼び出すか、
新しいアクティビティを割り当ててください。完了したアクティビティに `Character::cancel_activity` を呼び出すと、コピーが
`Character::backlog` に入り、完了済みのアクティビティを再開できてしまうため、呼び出さないでください。
