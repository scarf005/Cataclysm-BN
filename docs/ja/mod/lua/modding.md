---
title: Lua MOD の作成
---

## ゲーム実行中の Lua の再読み込み

`Reload Lua Code` にキーを割り当てて押すか、Lua コンソールで `gdebug.reload_lua_code()` を実行します。初期状態ではキーは
割り当てられていません。ゲームはファイルを監視しないため、手動で実行する必要があります。[`preload.lua`](#preloadlua) と
[`main.lua`](#mainlua) が再び実行されます。ゲームの再起動が必要なものは
[スクリプトの例](./cookbook.md#ゲーム実行中の-lua-の再読み込み)にあります。

通常の Lua スクリプトからこのコマンドを実行すると、予期しない結果になることがあります。

## ゲームデータを読み込む順序

(R) を付けた手順は、Lua の再読み込みでも実行されます。JSON は再び読み込まれません。

1. (R) Lua を使う MOD ごとに [`preload.lua`](#preloadlua) を実行します。
2. MOD の JSON を読み込みます。
3. 読み込んだデータを確定します。`copy-from` はここで処理されます。
4. Lua を使う MOD ごとに [`finalize.lua`](#finalizelua) を実行します。
5. データが正しいか検査します。
6. (R) Lua を使う MOD ごとに [`main.lua`](#mainlua) を実行します。

3 つのスクリプトはすべて任意です。

### `preload.lua`

フックを登録し、アイテムの使用効果など JSON が参照する関数を登録します。

### `finalize.lua`

`copy-from` を処理した後の JSON の定義を変更するためのものですが、まだ API がありません。

### `main.lua`

MOD の実行時の状態、ゲーム開始時の初期化、セーブとロード、`preload.lua` で登録したフックの内容を書きます。
