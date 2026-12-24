# 罠

### trap

```json
{
  "type": "trap",                // 罠を定義します
  "id": "tr_caltrops_glass",     // 固有のID
  "name": "glass caltrops",      // 表示名
  "color": "dark_gray",          // タイルが無効、またはスプライトがないときに表示する記号の色
  "symbol": "_",                 // タイルが無効、またはスプライトがないときに表示する記号
  "looks_like": "tr_caltrops",   // タイルセットにこの罠のタイルがない場合に代わりに使うタイル
  "visibility": 6,               // プレイヤーが設置していない罠の見つけにくさ。感知と比較します。0ならプレイヤーには常に見えます
  "avoidance": 6,                // 踏んだときの避けにくさ。0なら踏んでも作動しません
  "difficulty": 0,               // 解除の難しさ。高いほど難しくなります
  "action": "caltrops_glass",    // 作動したときの動作。詳しくは下記を参照してください
  "spell_data": { "id": "spell_trap_can_alarm_trigger" },   // `spell` 動作の罠が唱える呪文の `id`
  "map_regen": "microlab_shifting_hall",    // `map_regen` 動作の罠が、その区域に適用する `mapgen_update` の項目
  "remove_on_trigger": true,     // 作動後に罠を取り除くかどうか。残って何度も作動させる場合は省略します。地形が作る罠には推奨しません
  "trigger_items": [ "tripwire", "shotgun_d", { "item": "shot_hull", "quantity": 2, "charges": 1 } ],   // 作動したときに出るアイテム。`quantity` 回生成し、それぞれ `charges` の量にします(弾薬のように既定のスタック数があるアイテムで使用)。`beartrap`、`snare_light`、`snare_heavy`、`pit_spikes`、`pit_glass`、`crossbow` は動作自体もアイテムを落とします
  "drops": [ "tripwire", "shotgun_d", { "item": "shot_00", "quantity": 2, "charges": 1 } ],   // 解除に成功したときに出るアイテム。`quantity` と `charges` の使い方は `trigger_items` と同じです
  "vehicle_data": {              // 車両の車輪が通ったときの動作。プレイヤーやモンスターが踏んだときの動作とは別です
    "do_explosion": true,        // trueなら、罠を踏んだ車両タイルだけにダメージを与える代わりに爆発を起こします
    "damage": 1000,              // 罠を踏んだ車両タイルへのダメージ。`do_explosion` がtrueなら爆心地の基本ダメージ
    "shrapnel": 8,               // 爆発する場合の破片ダメージ
    "sound_volume": 10,          // 作動時の音量。省略できます
    "sound": "Boom!",            // メッセージログに「You hear %s」の形で表示する音の説明
    "sound_type": "explosion",   // 使用できる種類: background, weather, music, movement, speech, activity, destructive_activity, alarm, combat, alert, order
    "sound_variant": "default"   // 使用する音のバリエーション
  },
  "benign": true,                // 寝袋や漏斗のような無害なものであることを示します。踏むときにプレイヤーへ確認せず、`PATH_AVOID_DANGER_2` フラグを持つモンスターも避けません。実際に害を与える `action` と一緒に使わないでください
  "funnel_radius": 200           // 漏斗で使います。雨のとき、この値に応じて水を集め、同じタイルの空の容器を満たします
  "floor_bedding_warmth": -1000, // 寝袋などで使います。その上で眠るときに加わる暖かさ
},
```

#### action

次の動作を使えます。`none`、`ledge`、`map_regen`、`spell`、`lua` は trapfunc.cpp に、それ以外は
`data/json/lua/trap_actions.lua` にあります。

- `none` - 何もしません。漏斗など、罠としての動作が不要なものに使います。
- `bubble` - 気泡緩衝材を踏んだときの破裂音だけを出します。
- `glass` - 踏んだ対象に軽い切断ダメージを与え、ガラスの割れる音を出します。
- `cot` - プレイヤーとNPCには安全ですが、モンスターはつまずいて1ターンを失います。
- `beartrap` - ダメージを与え、対象が抜け出すまでそのタイルに拘束します。拘束した場合、罠のアイテムは対象が抜け出した後に落ちます。
- `board` - 踏んだ対象に軽いダメージを与え、行動力を減らします。
- `caltrops` - 踏んだ対象にダメージを与え、行動力を減らします。
- `caltrops_glass` - 基本の効果は `caltrops` と同じで、さらにガラスの割れる音を出します。
- `tripwire` - 対象がつまずくと軽いダメージを与え、隣へ押し出して行動力を減らします。
- `crossbow` - 刺突ダメージを与えますが、外れることもあります。ボルトは壊れることがあるため、動作自体が落とします。
- `shotgun` - 作動させた対象に大きな銃弾ダメージを与えます。罠のIDが `tr_shotgun_2` の場合は、1回ではなく2回命中します。
- `blade` - 作動させた対象を刃で打ち、打撃ダメージと切断ダメージを与えます。
- `snare_light` - ダメージを与え、対象が抜け出すまでそのタイルに拘束します。効果が切れると関連するアイテムが出ます。
- `snare_heavy` - `snare_light` に似ていますが、ダメージが大きく、対象が抜け出したときに出るアイテムも異なります。
- `landmine` - 中程度のダメージと大量の破片を伴う爆発を起こします。
- `boobytrap` - 効果は `landmine` と同じで、作動時のメッセージだけが異なります。
- `telepad` - 対象を8タイル以内のランダムな場所へテレポートさせ、teleglow効果を与えます。壁の中へ移動する危険があります。
- `goo` - プレイヤーとNPCは粘液で動きが遅くなり、ダメージを受けることがあります。スライム以外のモンスターは速度が下がり、ロボット以外は
  スライムに変わります。
- `dissector` - 対象に切断ダメージを与えます。`ROBOT` 種には効きません。
- `pit` - 対象は落下ダメージを受け、よじ登って出るまで動けません。
- `pit_spikes` - `pit` に棘のダメージが加わります。棘が折れるとアイテムが出て、地形が `t_pit` に変わることがあります。
- `pit_glass` - `pit_spikes` に似ていますが、壊れると木の槍ではなくガラス片が出ます。
- `lava` - 作動させた対象に大きな熱ダメージを与えます。
- `portal` - 現在は `telepad` と同じ効果です。
- `sinkhole` - 作動すると地形を `t_pit` に変え、穴に落ちる効果を起こします。プレイヤーは、引っかけ鉤、鞭、長いロープのいずれかを
  持っているか、Web Diverの変異があれば、落下を防ごうと試みることができます。
- `ledge` - 下の階に落ち、落下ダメージを受けることがあります。
- `temple_flood` - 奇妙な寺院で、周辺の床を深い水に変えるハードコードされたイベントを起こします。NPCやモンスターではなく、プレイヤーだけが
  作動させられます。
- `temple_toggle` - 奇妙な寺院で、赤・緑・青のパズルタイルを床と壁の間で切り替えます。プレイヤーだけが作動させられます。
- `glow` - プレイヤーとNPCに、ランダムで放射線または閃光の効果を与えます。モンスターは代わりに酸のダメージを受けるか、速度が下がることが
  あります。
- `hum` - かろうじて聞こえる音から耳をつんざく音まで、ランダムな音量でうなります。
- `shadow` - 近くに影のモンスターを召喚します。プレイヤーだけが作動させられます。
- `map_regen` - 罠の `map_regen` で指定したmapgen更新を、罠のあるマップタイルに適用します。更新が罠を取り除いたり変えたりする可能性が
  あるため、`remove_on_trigger` と `trigger_items` は処理しません。
- `drain` - 防具と耐性を無視して、対象にごくわずかなダメージを与えます。
- `spell` - 罠の `spell_data` で指定した呪文を、作動させた対象を中心に唱えます。呪文にはたいてい `min_aoe` が必要で、すべての呪文効果が
  正しく働くわけではありません。
- `snake` - `shadow` と同じように、近くに影の蛇を召喚します。NPCとモンスターも作動させられます。

#### Luaによる動作

それ以外の `action` は、`game.itrap_functions` にあるLua関数の名前です。ゲームは罠を読み込むときに関数を探すため、`preload.lua` で登録して
ください。C++にもLuaにもない名前はエラーになります。

| paramsのフィールド | 説明                                                              |
| ------------------ | ----------------------------------------------------------------- |
| `target`           | 罠の上のアバター、NPC、モンスター。アイテムが当たった場合は `nil` |
| `pos`              | 罠のある場所。対象のいる場所とは異なることがあります              |
| `trap`             | 罠のID                                                            |
| `name`             | 翻訳された罠の名前                                                |

罠が作動したら `true` を返してください。すると対象が罠を知ります。`trigger_items` と `remove_on_trigger` を適用するには `finish_trap_at` を
呼び出します。アバターのテレポートなど、マップを動かす処理より先に呼び出してください。

```lua
-- preload.lua
game.itrap_functions["my_whoopee_cushion"] = function(params)
  if not params.target then return false end
  gapi.sound({ pos = params.pos, volume = "60 dB", category = "alarm", text = "Pfft!" })
  gapi.get_map():finish_trap_at(params.pos)
  return true
end
```

MODが既存のLua動作と同じ名前で関数を登録すると、その動作を使うすべての罠に新しい関数が適用されます。
