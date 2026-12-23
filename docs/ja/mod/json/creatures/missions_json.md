---
title: ミッションの作成
---

## ミッション開始時の目的地の指定

`mission_definition` の `start` に `assign_mission_target` を指定すると、ゲームは条件に合う地形を探して目的地に設定します。
**目的地を見つけることも生成することもできない場合、ミッションは開始されません。**
アイテムの付与やマップの変更など、ほかの開始時の効果も発生しません。
NPC からの依頼は、条件が変わった後にもう一度引き受けることができます。

次の例では、地下 2 階でネクロポリス内の指定した地形を探します。

```json
{
  "start": {
    "assign_mission_target": {
      "om_terrain": "necropolis_c_44",
      "om_special": "Necropolis",
      "search_range": 180,
      "z": -2,
      "reveal_radius": 1
    }
  }
}
```

- `om_terrain` は目的地とするオーバーマップの地形 ID です。必須項目はこれだけです。
- `om_terrain_match_type` の既定値は `TYPE` です。方向を示す接尾辞を除いた基本地形 ID を比較します。
- `om_special` には、その地形を含む特殊地形の ID を指定します。既存の地形が見つからなければ、配置条件に従って特殊地形全体の配置を試みます。
- `must_see` が `true` の場合、プレイヤーがすでに見た地形だけが候補となり、新しい地形は生成されません。
- `min_distance` と `search_range` は最短距離と探索範囲です。`z` には探索する階層の絶対座標を指定します。
- `reveal_radius` は目的地の周囲を地図に表示する半径です。距離と半径の単位はオーバーマップのタイルです。

[ミッション定義と全パラメーターの解説（英語）](../../../../en/mod/json/creatures/missions_json.md#assign_mission_target)
