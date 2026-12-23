---
title: JSONフラグ
---

## 家具と地形

### 調査アクション

家具や地形の `examine_action` に指定する名前です。C++ で実装されたものと Lua で実装されたものがありますが、JSON での書き方は同じです。

- `aggie_plant` 植物を収穫します。
- `autodoc` オートドックのコンソールメニューを開きます。正しく動作するには `AUTODOC` フラグと、`AUTODOC_COUCH` フラグを持つ隣接した家具が必要です。
- `autoclave_empty` 汚染された CBM が入っていて、プレイヤーが十分な水を持っていれば、オートクレーブを作動させます。
- `bars` 体が不定形（AMORPHOUS）なら鉄格子の間をすり抜けます。
- `cardreader` 有効なカードでカードリーダーを使うか、ハッキングを試みます。
- `chainfence` 金網柵を乗り越えます。
- `controls_gate` 接続されたゲートを操作します。
- `dirtmound` 種や植物を植えます。
- `elevator` エレベーターで別の階へ移動します。
- `fault` 説明のメッセージを表示するだけです。
- `flower_poppy` 変異したケシを摘みます。
- `fswitch` スイッチを切り替えると岩が動きます。
- `fungus` 地形が崩れ、胞子を放出します。
- `gaspump` 給油機を使います。
- `none` 何もしません。
- `pedestal_temple` 石化眼球を持っていれば神殿を開きます。
- `pedestal_wyrm` ウィルムを出現させます。
- `pit_covered` 落とし穴の覆いを外します。
- `pit` 板材があれば穴を覆います。
- `portable_structure` テントなどの携帯できる構造物を片付けます。
- `recycle_compactor` 純粋な金属の物体を基本的な形に圧縮します。
- `rubble` シャベルがあれば瓦礫を片付けます。
- `safe` 金庫破りを試みます。
- `shrub_marloss` マーロスの茂みから実を摘みます。
- `shrub_wildveggies` 藪から野生の野菜を摘みます。
- `slot_machine` ギャンブルをします。
- `toilet` 便器の水を飲むか、汲みます。
- `trap` 罠を操作します。
- `water_source` 水源の水を飲むか、汲みます。

[すべてのフラグとアクションの一覧（英語）](../../../en/mod/json/json_flags.md)
