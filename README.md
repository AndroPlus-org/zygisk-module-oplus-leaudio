# OPlus LE Audio Unlock (Zygisk)

ColorOS の Bluetooth スタック（`libbluetooth_jni.so`）を `com.android.bluetooth` のメモリ上でパッチし、OPPO / OnePlus 以外の LE Audio 対応イヤホンを LC3 で接続できるようにする Zygisk モジュールです。

ファイルを差し替える [magisk-module-oplus-leaudio](https://github.com/AndroPlus-org/magisk-module-oplus-leaudio) と違い、パッチ箇所をログ文字列と命令の形から実行時に探すため、固定オフセットや sha256 に依存しません。

- 動作確認: OPPO Find N6（CPH2765）`CPH2765_16.0.10.500(EX01)` + MOONDROP Sparxie、KernelSU + ZygiskNext
- 必要なもの: arm64 端末、Zygisk（Magisk の Zygisk または KernelSU + ZygiskNext）

## パッチの内容

| 名前 | 探し方 | 変更 | 効果 |
| --- | --- | --- | --- |
| `adv-strip` | `adv data modified: removal of lea uuids` を参照する関数の先頭にある `cmp w2, #2` / `b.eq` / `cbnz w2` | `cbnz` を無条件分岐に | 広告データから LE Audio UUID を削除しない |
| `gatt-filter` | `index:{} uuid:{}` 直後の UUID ループから呼ばれ、`bl` / `tbz w0, #0` / `mov w0, #1` の形を持つ判定関数 | 判定呼び出しを `mov w0, #1` に | GATT 探索結果の LE Audio UUID（PACS / ASCS / CSIS / VCS など）を残す |
| `vcp-timeout` | `Operation {} is taking too long for devices:` を参照する関数（VCP の操作監視タイマー） | 再待機の代わりに操作をキューから外し、`StartQueueOperation`（`Current operation_id: {}` を参照する関数）を呼ぶコードを生成 | 値が変わらない VCP 命令に応答しないイヤホンで、音量変更が永久に止まる問題を防ぐ |
| `game-mode` | 読み取り専用データ内の文字列 `persist.bluetooth.gamemode` | `persist.bluetooth.gamemod0`（存在しないプロパティ名）に1文字書き換え | ゲーム起動時や設定が残ったときに、音楽でもマイク付きの双方向構成が強制され、ストリームが開始できずに途切れる問題を防ぐ |

`game-mode` について: ColorOS はゲーム中に `persist.bluetooth.gamemode` を `true` にし、Bluetooth スタックはこれを見て GAME（再生＋マイク）の構成を選びます。マイクを使わない再生ではマイク方向のストリームが開始されず、2秒でタイムアウトして切断・再接続を繰り返します。スタックはこのプロパティを読むだけなので、名前を変えるとすべての読み取りが既定値の `false` になります。ColorOS の LE Audio ゲーム用低遅延（マイク付き）機能はすべての LE Audio 機器で無効になります。

`vcp-timeout` は、インスタンスのグローバル変数、操作リストのオフセット、ノードを指すレジスタ、再開位置を元の関数から読み取ってコードを組み立てます。外した操作オブジェクトは解放しません（実行中のアラームコールバックが自分のアラームを解放してしまうため）。打ち切りのたびに数十バイトが解放されずに残りますが、実用上の問題はありません。

`applied=` に4つすべてが出ていれば有効です。どれかの形が一致しない場合、そのパッチは当てずにライブラリをそのままにします。すでにパッチ済み（ファイル差し替え版を含む）の場合も何もしません。

### いつ当てるか

`com.android.bluetooth` でだけモジュールを残し、`libnativeloader.so` の `android_dlopen_ext` を PLT フックします。`libbluetooth_jni.so` が読み込まれた直後、`JNI_OnLoad` が実行される前にパッチします。フックできない場合は、2 ms 間隔でライブラリの読み込みを監視して当てます。

結果は `/data/misc/bluetooth/zygisk-oplus-leaudio.status` に書き出します（ColorOS ではこのタグの logcat 出力が表示されないことがあります）。

```
pid=14520
adv-strip=applied +0x4e22d4 fn 0x4e2274
gatt-filter=applied +0x59c25c gate 0x59c25c
vcp-timeout=applied +0x6cb644 fn 0x6cb56c node x21 list +0x30 queue 0x6cadc8
game-mode=applied +0x5a110 string 0x5a0f7
applied=4 via=dlopen hook
hook=installed mapped=1 dev=254:66 inode=72 commit=0 dlopen_ext=1 dlopen=0
```

`commit=0` は `dlopen` のフック登録が失敗したことによるもので、`libnativeloader.so` が `dlopen` をインポートしていないためです。`android_dlopen_ext` のフックが入っていれば問題ありません。

### 起動時の処理（service.sh）

一時 root などで Zygisk の読み込みが遅れると、起動時の Bluetooth プロセスにモジュールが入っていないことがあります。`service.sh` は Bluetooth プロセスが安定してから状態ファイルを確認し、そのプロセスのパッチ結果がなければ1回だけ再起動します。その後 LE Audio イヤホンを接続します。結果は `/data/adb/modules/zygisk-oplus-leaudio/service.log` に記録されます。

## 使い方

1. ファイル差し替え版（`oplus-leaudio-unlock`）を入れている場合は削除します。
2. モジュールをインストールして再起動します。
3. イヤホンの登録をすべて解除します。
4. イヤホンをペアリングモードにし、スマホの近くに置いて、Magisk / KernelSU マネージャーでこのモジュールのアクションボタンを押します。

アクションボタンは、まず登録済みの LE Audio イヤホンへの接続を試します。つながらなければ周辺を約12秒検索し、LE Audio の広告を出している機器のうち、未登録のものや Classic だけで登録されているものを LE でペアリングしてから接続します。設定アプリからペアリングすると Classic（A2DP）としてだけ登録されることがありますが、その場合もアクションボタンで LE に登録し直せます。

近くにいる他人のイヤホンを拾わないよう、電波の強い機器（RSSI -70 dBm 以上）だけを対象にします。見つからないときは、イヤホンをスマホに近づけてからもう一度押してください。

ターミナルから操作する場合:

```sh
sh /data/adb/modules/zygisk-oplus-leaudio/leatool.sh pair-auto
sh /data/adb/modules/zygisk-oplus-leaudio/leatool.sh pair-le <MAC>...
sh /data/adb/modules/zygisk-oplus-leaudio/leatool.sh connect-all
sh /data/adb/modules/zygisk-oplus-leaudio/leatool.sh list
```

### leatool のコマンド

root（または system 権限 uid 1000）で `app_process` から動く補助ツールです。ソースは `tools/src/LeaTool.java` にあります。

| コマンド | 内容 |
| --- | --- |
| `list` | 登録済み機器の LE Audio UUID、各プロファイルのポリシーと接続状態を表示 |
| `pair-auto [秒]` | 約12秒（指定可）検索し、ペアリングモードの LE Audio イヤホン（RSSI -70 dBm 以上）を `pair-le` する |
| `scan [秒]` | 検索で見えた LE 機器をすべて表示（電波強度、名前、LE Audio の印）。見つからないときの調査用 |
| `pair-le <MAC>...` | Classic だけの登録を消して LE でペアリングし直し、LE Audio UUID を取得して A2DP / HFP を禁止 |
| `connect <MAC>` | LE Audio / CSIP / VCP を許可し、BASS と A2DP / HFP を禁止してから LE Audio で接続 |
| `connect-all` | LE Audio UUID を持つ登録済み機器をすべて接続 |
| `classic-off <MAC>` | A2DP / HFP を禁止（LE で接続させたいときに使う） |
| `classic-on <MAC>` | A2DP / HFP を許可に戻す |
| `policy <MAC> <profileId> <value>` | `setConnectionPolicy` をそのまま呼ぶ |
| `vcp-volume <MAC> <0-255> [group]` | VCP の `setDeviceVolume` をそのまま呼ぶ（調査用） |

## 既知の問題と対処

- **自動で再接続しない**: ColorOS は Targeted Announcement を受けたときだけ LE Audio を自動接続しますが、Sparxie は General Announcement しか出しません。Bluetooth を入れ直した後やケースから出し直した後は、アクションボタンで接続してください。
- **Classic で登録・接続されてしまう**: ColorOS はホワイトリスト外の機器の LE Audio ポリシーをペアリング直後に「禁止」にし、A2DP / HFP を許可に戻します。Classic で接続中のイヤホンは LE 接続を受け付けないため、`connect` は A2DP / HFP を禁止してから接続します。Classic に戻すときは `classic-on <MAC>` を実行します。
- **root から実行するとペアリングできない**: Bluetooth サービスは uid 0 からの `createBond` を拒否します。`leatool` は root で起動されると自動で uid 1000 に切り替わります。
- **BASS を有効にすると Bluetooth が落ちる**: ホワイトリスト外の機器で `OplusBassClientService` が null になり、`com.android.bluetooth` がクラッシュします。`connect` は BASS を必ず禁止にしてから接続します。
- **再生やゲームで途切れて再接続される**: `persist.bluetooth.gamemode` による双方向構成が原因です。`game-mode` パッチで回避しています。値は `su -c getprop persist.bluetooth.gamemode` で確認できます（root でないと見えません）。
- **ペアリングモードでも見つからない**: イヤホン側の LE Audio 設定がオフだと、LE Audio の広告を出しません。MOONDROP Sparxie では、設定アプリから Classic でペアリングしたあとなどに MOONDROP アプリの LE Audio 設定がオフに戻されることがあります。アプリでオンにしてからペアリングモードにしてください。`leatool.sh scan` で `lea=true` の機器が出るかを確認できます。
- **設定画面に同じイヤホンが2つ表示される**: 左右が別々の LE 機器として登録されるためです（ColorOS は他社製イヤホンの左右をまとめて表示しません）。動作には影響しません。
- **VCP を無効にしてはいけない**: LE Audio のメディア音量は絶対音量（スマホ側では減衰させず、VCP でイヤホンの音量を変える方式）なので、VCP を無効にすると音量キーが効かなくなります。
- **左右が別グループになる**: CSIS の登録順によっては、同じ SIRK なのに左右が別グループとして保存され、片耳しか鳴りません。`/data/misc/bluedroid/bt_config.conf` で、2台目の `DeviceGroupBin` と `CsisSetInfoBin` の3バイト目（グループ ID）を1台目に揃えてください。編集するときは Bluetooth をオフにし、`com.android.bluetooth` を `kill -STOP` してから行い、その後プロセスを kill して再起動させます。

## ビルド

```sh
bash build.sh
```

`out/` に次のものができます。

- `zygisk/arm64-v8a.so`: モジュール本体
- `lea_scan`: パッチ箇所の検出結果を確認するツール（端末上で `lea_scan <libbluetooth_jni.so> [out.so]`）
- `bin/leatool.dex`
- `zygisk-oplus-leaudio-<version>.zip`: インストール用 zip

必要なもの: Android NDK、JDK 11 以降、Python 3、Android SDK（platform android-36、build-tools 36.0.0）

他の端末やビルドで使えるかは、まず `lea_scan` で3つとも `FOUND` になるかを確認してください。

## ライセンス

`jni/zygisk.hpp` は [topjohnwu/zygisk-module-sample](https://github.com/topjohnwu/zygisk-module-sample) の Zygisk API ヘッダーで、ファイル先頭の許諾条件に従います。
