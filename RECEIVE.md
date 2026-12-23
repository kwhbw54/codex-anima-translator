# 受信アダプター契約

Batch 010では、受信元から渡されたTCPペイロードを `ChatStream` に渡す境界を追加する。Linuxの非特権GUIを `--receive-stdin` で起動し、起動元が渡したパイプの読み取り端から受信する。書き込み端は受信元の専用プロセスに渡す。パイプに接続するプロセスは起動元が選び、リーダーとライターは各1つとする。GUIはQtのファイル記述子通知で読み取る。[QtのQSocketNotifier](https://doc.qt.io/qt-6/qsocketnotifier.html) · [Linuxのpipe(7)](https://man7.org/linux/man-pages/man7/pipe.7.html)

受信元で対象の受信方向を選び、TCPペイロードと接続の生存期間だけを渡す。送受信IP、ポート、TCPヘッダー、認証情報をこの境界の項目に含めない。入力レコードとチャット履歴はメモリで扱う。診断には理由を出力し、設定には表示設定のみを保存する。出所と言語の未確認なイベントは共有履歴に原文を表示する。[既存の受信・データ保護方針](DESIGN.md)

## レコード形式

パイプ上のCACT内部形式 v1。各レコードは固定24バイトのヘッダーと、指定サイズのペイロードで構成する。複数バイトの整数はリトルエンディアン。

| オフセット | サイズ | フィールド |
| ---: | ---: | --- |
| 0 | 4 | ASCII `CACT` |
| 4 | 1 | バージョン `1` |
| 5 | 1 | レコード種別 |
| 6 | 2 | 予約。ゼロ |
| 8 | 8 | 接続ID。ゼロ以外 |
| 16 | 4 | TCPシーケンス番号 |
| 20 | 4 | ペイロードのバイト数 |

| 種別 | ペイロード | シーケンス番号と動作 |
| --- | --- | --- |
| `1` 開始 | 0バイト | 最初のペイロードバイトのシーケンス番号。新しい接続IDで再構築を開始する。前の接続が残っている場合は先に終了する。 |
| `2` セグメント | 1〜65,536バイト | このペイロードの先頭バイトのシーケンス番号。検証したレコードを `ChatStream` に渡す。 |
| `3` 終了 | 0バイト | ゼロ。再構築を終了し、未完成フレームを破棄する。 |

受信元は、1本のパイプ内で増加する接続IDを割り当て、開始位置を確認できた接続を選ぶ。欠落が確定して連続性を維持できない場合は、その接続を終了する。CACTは同時に1接続を扱う。古い接続IDや開始されていない接続のレコードは、そのレコードだけを破棄する。TCPシーケンス番号の周回、再送、競合、欠落・アイドルタイムアウトの処理には既存の再構築を使う。タイムアウト後に再開するときも、確認した開始位置と新しい接続IDを渡す。

GUIは1回の読み取りを16 KiBに制限し、組み立て中のレコードを65,560バイトまで保持する。ヘッダーが契約に違反した場合は入力を終了する。EOFや読取エラーでも未完成レコードと接続を破棄する。受理済みの履歴はウィンドウに残す。

## 実ゲーム接続の確認状況

2026年12月9日（JST）に公式の利用規約、ヘルプ、パッチノートを確認した。規約は他者アカウントへのアクセス、サービス妨害、アクセス制限の回避を禁止している。個人翻訳目的での通信の受動取得と処理については、確認した資料から許容範囲を特定できなかった。公開チャットの外部出力仕様も確認できていない。[利用規約](https://codexreborn.com/terms/?ui=en) · [公式ヘルプ](https://codexreborn.com/anima/ja/help/) · [パッチノート](https://codexreborn.com/anima/patch-notes/)

既存の受信観測2件はフレーム形式の仮説を支持する。現行クライアントで第三者の公開チャットを識別し、私的通信から分離するための根拠は不足している。実通信の取得とデコード検証は、受動取得の許容範囲を確認した後に行う。現段階のパイプ入力は合成試験用とし、出所が未確認の入力は原文表示にとどめる。[既存の観測と運用条件](DESIGN.md#観測値)

ゲーム内クライアントの1.0.66には、設定言語と異なるチャット行の末尾にあるマークを押して1行ずつ翻訳する機能がある。[公式パッチノート 1.0.66](https://codexreborn.com/anima/patch-notes/1.0.66/?ui=en)

### Batch 012のパケット受信可否

最終の入力方式はパケット受信を優先する。Workからはゲーム窓のPIDを参照できず、`AF_PACKET` の初期化は `EPERM` になった。ゲームホスト側では、ゲームのPIDが所有する確立済みIPv4 TCP接続を1件照合した。sudoで起動した専用の `tcpdump` から受信側の1フローをパイプに渡した試験では、一般チャットに送った合成テスト文を受信データから1件確認した。[Linuxのpacket(7)](https://man7.org/linux/man-pages/man7/packet.7.html)

既存の `0x0277` デコーダーでは最初のテスト文をチャットフレームとして認識できなかった。検査ツールは送信した合成テスト文を含む場合だけ、候補Opcode、フレーム長と本文の位置を報告する。通常の公開チャットを翻訳するには、パケットに含まれるチャンネルの識別を検証する必要がある。現行の `--receive-stdin` は未確認チャットの原文表示用。既存の `ReceiveAdapter`、`ChatStream`、TCP再構築の合成試験を維持する。

### ゲームホストでの受信プローブ

Ubuntuではビルドに `libpcap-dev` を使う。実行には `iproute2`、`xdotool` と、ゲームホスト上で受信権限を持つWiresharkの `dumpcap` または `tcpdump` を使う。[dumpcapの引数](https://www.wireshark.org/docs/man-pages/dumpcap.html) · [tcpdumpの引数](https://man7.org/linux/man-pages/man8/tcpdump.8.html)

~~~bash
cmake -S . -B build-packet -G Ninja -DCACT_BUILD_PACKET_PROBE=ON
cmake --build build-packet --target cact-packet-probe --parallel 4
xdotool search --onlyvisible --name '^Codex Anima$' getwindowgeometry %@
python3 -B tools/probe_game_packets.py --window "$game_window_id"
~~~

`--marker` と `--normal-test` の両方を省くと、PID、ソケット、経路だけを照合する。接続を確認できたら、公開チャットに送る合成テスト文を指定する。`Watching` 表示後、20秒以内に同じ文を1回送る。既存権限のある `dumpcap` を使う場合は下記の `sudo -v` と `--sudo-tcpdump` を省く。`--sudo-tcpdump` 使用時もプローブとGUIは通常ユーザーで動作し、`tcpdump` は受信インターフェースを開いた後にゲームユーザーへ権限を落とす。

~~~bash
sudo -v && python3 -B tools/probe_game_packets.py --window "$game_window_id" \
  --checker ./build-packet/cact-packet-probe --marker 'CACT synthetic lantern check' --sudo-tcpdump
~~~

捕捉フィルターは確定した1フローの送受信IP・送受信TCPポートで受信方向を指定する。検査側でも同じ組と方向を照合する。最大2,048パケット・20秒のパイプ入力を受け付け、再構築後の試験データの保持は256 KiBまで。本文や発言者名をログに出さない。候補Opcodeは合成テスト文の前後のバイト数と整合する仮説を示す。

### 一般チャットの受信形式を1件照合する（Linux 開発用）

2026年12月23日（JST）、Linux実機で本人が一般チャットに送った異なる合成テスト文2件を、受信方向でそれぞれ1件ずつ照合した。どちらも Opcode は `0x001F` で、ボディは先頭4バイト（意味は未確定）、2バイトのリトルエンディアン本文長、UTF-8本文の順で、末尾の追加データはなかった。初回の受信終了コード137で判定を保存できなかった試行はこの2件に含めていない。共通デコーダーの回帰テストは別の合成データでこの構造を再現する。Windows実機での受信と、発言者の種別の判定は未検証。

許容範囲を確認したゲームホストで、自分が送るテスト文だけを照合する。ゲーム画面を1つだけ表示し、同じデスクトップの端末で実行する。開発用の `build/linux/cact-packet-probe` を使う。上の手順でビルドした場合は `--checker ./build-packet/cact-packet-probe` を追加する。

~~~bash
sudo -v && python3 -B tools/probe_game_packets.py --normal-test --sudo-tcpdump
~~~

1. 表示された `CACT normal` から始まるテスト文を末尾までコピーする。
2. 端末で Enter を押し、「受信準備完了」が出たら、すぐにゲームの［一般］へその文を1回だけ送る。自動送信は行わない。
3. 受信は最長20秒、終了待ちは通常2秒以内。判定は端末と `build/linux/normal-test-*.json` に出る。ファイルは所有者だけが読める。照合ツールは生パケット、本文、発言者、接続先を記録せず、履歴や翻訳サービスに送らない。起動中のCACTの通常処理は独立して動作する。

| 判定 | 読み方 |
| --- | --- |
| `selected_packets=0` | 対象の受信データがない。接続や画面を確認する。 |
| `marker_occurrences=0` | 受信データ中にテスト文がない。送信のタイミングや文面を確認する。 |
| `marker_occurrences=1`、`normal_candidates=1`、`opcode=0x001f` | 共通デコーダーが一般候補の本文全体を照合した。本文はボディ先頭から6バイト目（先頭を0とする）で始まり、末尾の追加データはない。 |
| テスト文を検出しても形式が出ない | 部分一致、別形式、重複などのため、一般の根拠に使わない。 |

受信が強制終了（終了コード137など）した場合や、末尾のパケットが欠けた場合も、それまでに解析できた判定には `capture_complete=false` を付けて保存する。コマンドは異常終了を返す。このときの件数は受信できた範囲に限られる。

照合が成功しても `sender_verified=false` のまま。一般にプレイヤー・NPC・アニマの発言が混在する可能性を考慮し、受信元と発言者の種別を別々に判定する。先頭4バイトの値、名前の有無、本文、表示色だけでプレイヤーと決めない。

一般のパケットはサーバー由来かつプレイヤーと確認できた発言だけを翻訳対象にする。受信プロセスはその場合だけ `"speaker":"player"` を付け、アプリ側でも一般のパケットにこの項目がなければ破棄する。NPC、アニマ、種別不明は翻訳・履歴へ渡さない。現行の `0x001F` は常に種別不明としてフレーム同期とテスト文の照合だけに使う。一般を自動翻訳するには、プレイヤーの実例に加えてNPCとアニマの発言を除外できる根拠が必要。

### 開発用の一般チャット診断ログ

受信プロセスに環境変数 `CACT_001F_LOG_DIR` で既存の専用ディレクトリの絶対パスを渡すと、`normal-001f.jsonl` に追記する。既定は無効。Linux の開発用受信器と Windows の共通受信処理では、フレーム同期と再構築の後に完成した `0x001F` を1件ずつ記録する。画面OCRだけで動く構成では記録されない。Linux の `--normal-test` 単体では、照合が一意に成功したテスト文の形式のみが対象となる。

| 項目 | 意味 |
| --- | --- |
| `time`、`session`、`sequence` | 解析した時刻（UTCオフセット付き）、接続ごとに生成した記録用のランダムな値、記録順 |
| `opcode`、`body_bytes`、`layout_valid` | Opcode、ボディのバイト数、現在の一般候補の形式と一致したか |
| `text_bytes`、`test_format` | 本文のバイト数、合成テスト文の書式と一致したか。送信者の判定には使わない |
| `prefix_group` | 同じ接続内で先頭4バイトが同じものに付ける通し番号。最大4,096種類で、上限を超えた新しい値は `null` |
| `speaker` | 現時点の判定は `unknown`。番号が同じでも同一プレイヤーとは断定できない |

本文、名前、接続先、先頭4バイトの実値は保存しない。形式不一致なら本文に関する項目とグループ番号も記録しない。1ファイルの上限は1 MiB、直前の1世代は `normal-001f.jsonl.1` として残す。ログは端末内の調査用で、翻訳やチャット履歴には渡さない。変数を空にして受信プロセスを起動し直すと記録を停止できる。

一般の発言が少ないときは開発用の起動設定でログを有効にしたまま、通常プレイ後に次のコマンドで集計できる。受信器の起動中はテスト文を送らずに記録を続けられる。集計だけならゲームも受信器も起動する必要はない。

```sh
python3 -B tools/summarize_normal_frames.py "$CACT_001F_LOG_DIR"
python3 -B tools/summarize_normal_frames.py "$CACT_001F_LOG_DIR" --since 2026-12-23T00:00:00+09:00
```

現行ファイルと直前の世代を合わせて、テスト書式以外の候補数、直近5件の候補時刻、テスト書式、形式不一致を別々に確認できる。同じ接続の中で複数回出た候補のグループ数も集計する。グループの反復だけで発言者は判定できない。時刻の指定はその時刻を含み、壊れた行は時刻を判定できないため全期間で数える。ファイルが見つからない場合はエラーになる。0件の場合も、受信器が稼働していたかは別途確認する。

### パケットから翻訳までの1件試験

`--forward-marker` は、指定した合成テスト文が受信データ中に1回だけ現れ、一般候補または従来の名前付き候補の本文全体と1件だけ一致した場合に、そのテスト文をCACTへ渡す。発言者情報は空欄で渡す。診断は候補の数値と件数だけを標準エラー出力へ表示する。`--normal-test` とは併用できない。

~~~bash
cmake --build build-packet --target cact-overlay --parallel 4
sudo -v && python3 -B tools/probe_game_packets.py --window "$game_window_id" \
  --checker ./build-packet/cact-packet-probe --marker 'The copper lantern is ready.' \
  --sudo-tcpdump --forward-marker |
  QT_QPA_PLATFORM=xcb ./build-packet/cact-overlay --receive-public-chat-stdin \
    --dictionary "$local_dictionary"
~~~

`Watching` 表示後に、そのテスト文を一般チャットへ1回送る。訳文は受信試験終了後に表示される。テスト終了は設定画面の「アプリを終了」か端末の `Ctrl+C`。この試験の送信先は送信者自身が確認する。

分割した合成パケットでは、往路と別ポートのデータを破棄し、順序の入れ替わりと再送を処理した。合成パケット1件を `--forward-marker` で渡し、ローカルOllamaの `qwen2.5:3b` と6,395行の辞書を使って、透過オーバーレイに原文と日本語訳が出ることを確認した。

[暫定OCRの再起動手順](GUI.md#暫定ocrの再起動)では、画面上で一般と識別できたチャットを既存の共有履歴とローカル翻訳へ渡す。

## ビルドと合成検証

Qt 6のビルド前提は[PoCの起動手順](POC.md)を参照する。

~~~sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure

# 合成パイプ、2窓の原文表示、数量照合と翻訳の接続を検証
GSETTINGS_BACKEND=memory QT_QPA_PLATFORM=wayland QT_QUICK_BACKEND=software \
  ./build/cact-overlay-test displaysPipeChatInSharedHistory
GSETTINGS_BACKEND=memory QT_QPA_PLATFORM=wayland QT_QUICK_BACKEND=software \
  ./build/cact-ollama-test keepsOriginalVisibleWhenQuantityIsUnverified
~~~

合成チャットの実モデル起動は[ローカル翻訳の起動手順](TRANSLATION.md#起動)を参照する。暫定モデルの `qwen2.5:3b` とローカルのSQLite辞書を使う。

| 検証 | 結果 |
| --- | --- |
| Debug・Release・ASan/UBSan | CTestは各12/12合格。 |
| IPCとTCP再構築 | ヘッダーとボディの分割、64 KiBの上限、無効ヘッダーでの停止、EOF、シーケンス番号の周回、再送、欠落、新旧接続の分離を合成入力で確認。 |
| Wayland・XWayland | 非特権で動かし、パイプの原文表示を2窓で確認。合成Ollama応答を使って数量不一致時の原文表示と照合成功時の訳文反映を確認した。 |
| CLIの入力境界 | 合成パイプのEOFと不正レコードで入力を終了。パイプ以外の入力と翻訳オプションの併用を拒否。 |
| データ保護 | パイプで受けた合成マーカーがログ、設定、キャッシュに現れないことを確認。 |
| 実Ollamaと実用語辞書 | 図鑑1.0.62のCSVから6,395行をローカルに再生成。暫定モデル `qwen2.5:3b`（`357c53fb659c`）で英語と韓国語の合成リクエストが2件とも完了。XWaylandで原文と訳文の併記を確認。元CSVと辞書のハッシュはそれぞれ処理前後で一致。 |
