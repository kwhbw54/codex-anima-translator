# Batch 001 のビルドと検証

対象は #5、#15、#6、#19、#7、#17。最新の `main` の設計決議を適用し、ローカルPoC `3467c39` のフレーム検証、合成fixture、Qtオーバーレイを引き継いだ。アプリは起動時に英語・韓国語・日本語の合成チャット36件を再生する。各ウィンドウは、その一度の再生で登録した原文と固定訳を同じモデルから表示する。

## ビルドと起動

C++20、CMake 3.21以上、Qt 6.4以上が必要。Ubuntuでの依存パッケージは次のとおり。

~~~sh
sudo apt install build-essential cmake ninja-build qt6-base-dev qt6-declarative-dev \
  qt6-declarative-dev-tools qt6-qpa-plugins qt6-wayland libqt6sql6-sqlite fonts-noto-cjk \
  qml6-module-qtqml qml6-module-qtqml-models qml6-module-qtqml-workerscript \
  qml6-module-qtquick qml6-module-qtquick-window qml6-module-qtquick-controls \
  qml6-module-qtquick-templates qml6-module-qtquick-layouts
~~~

リポジトリのルートで、一般ユーザーとして実行する。

~~~sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS='-Wall -Wextra -Wpedantic'
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
./build/cact-overlay
~~~

右上の「ウィンドウを追加」で別のオーバーレイを開く。各ウィンドウはタイトルバーで移動し、縁でリサイズできる。ホイールとスクロールバーは操作したウィンドウの履歴をスクロールする。最後のウィンドウを閉じるとアプリが終了する。

## 合成入力と上限

| 境界 | 動作 |
| --- | --- |
| TCP再構築 | 受信方向の合成セグメントに、接続ごとに一意のIDと最初のペイロードのシーケンス番号を与える。32ビットの周回を扱い、順序入れ替わりと再送から連続列を作る。 |
| TCPの上限と破棄 | 1セグメントと将来方向の再構築窓は各64 KiB。送出済みの直近64 KiBと合わせて128 KiBのバイト領域を使う。同一範囲の競合、範囲超過、進展のない欠落2秒、連続バイトの進展がない15秒で接続を破棄する。切断時に既知の欠落を報告する。 |
| フレーミング | 6バイトLEヘッダー候補を使う。ボディ64 KiB、フレーム保持65,542 Bが上限。異常な過大長は再同期を推定せず、その接続を停止する。切断で途中のフレームを破棄する。 |
| Opcode登録 | 登録は最大16件。既定の登録は `0x0277` 候補1件。未知Opcodeは候補ヘッダーの長さだけ消費し、会話にしない。長さとUTF-8が妥当な合成チャットのチャンネルは未確定のまま、再生元は合成として扱う。 |
| 共有履歴 | 直近100件をメモリに保持し、名前・原文・訳文はそれぞれ最大65,536 UTF-16コード単位。同文が別フレームで届いた場合も別件として表示する。 |
| 私的通信 | 再構築と表示履歴はメモリ上で処理する。診断は種別を出力し、本文はプレーンテキストで表示する。保存機能と外部転送経路を持たない。 |

## 検証結果

2026-12-08 JST。Ubuntu 26.04.1 LTS x86_64、Linux 7.0.0-44、Clang 23.1.8、CMake 4.2.3、Qt 6.10.2、UID 1000。

| 検証 | 結果 |
| --- | --- |
| ビルド | Debugとテスト無効のReleaseでビルド成功。警告オプションは `-Wall -Wextra -Wpedantic`。 |
| CTest | 4/4合格。フレーミングとOpcode、TCP再構築、共有履歴とオフスクリーンGUI、私的通信の隔離プロファイルを検証。 |
| AddressSanitizer・UndefinedBehaviorSanitizer | GCC 15.2.0でデコーダーと受信テストの2/2が合格。 |
| Qt QML | `/usr/lib/qt6/bin/qmllint src/ui/Overlay.qml src/ui/ChatEntry.qml` は警告なし。 |
| X11のマウス操作 | Xvfb＋Openboxで、追加ボタン、タイトルバーのドラッグ、枠のドラッグ、ホイール、閉じる操作を実行。片方だけを移動し、460×440から522×464へリサイズした。ホイール操作後ももう片方は先頭表示を維持した。両方の最前面フラグと、最後のウィンドウを閉じた後の正常終了を確認。 |
| GNOMEのWayland・XWayland | 各バックエンドでQtテストが合格。共有モデル、窓の追加・終了、Qtイベントによる独立スクロール、サイズ変更を確認。 |
| 私的通信 | 合成Whisper・Private・Mailを保持する試験で、隔離した設定・データ・一時領域への書き込みと、診断への本文出力がないことを確認。オフスクリーン実行を `strace` し、インターネットソケットのシステムコールがないことを確認。 |

GUIの確認コマンド。X11では `xcb` でアプリを起動し、上の操作を行う。

~~~sh
QT_QPA_PLATFORM=xcb QT_QUICK_BACKEND=software ./build/cact-overlay
GSETTINGS_BACKEND=memory QT_QPA_PLATFORM=wayland QT_QUICK_BACKEND=software \
  ./build/cact-overlay-test -v1
GSETTINGS_BACKEND=memory QT_QPA_PLATFORM=xcb QT_QUICK_BACKEND=software \
  ./build/cact-overlay-test -v1
~~~

私的通信の出力とサニタイザーの確認コマンド。

~~~sh
ctest --test-dir build -R '^cact-privacy$' --output-on-failure
QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software \
  strace -f -qq -e trace=%network -o /tmp/cact-privacy-network.log \
  ./build/cact-overlay-test keepsPrivateContentInMemory

cmake -S . -B build-sanitize -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_COMPILER=/usr/bin/g++ \
  -DCMAKE_CXX_FLAGS='-Wall -Wextra -Wpedantic -fsanitize=address,undefined -fno-omit-frame-pointer'
cmake --build build-sanitize --target cact-decoder-test cact-receive-test --parallel 4
ASAN_OPTIONS=halt_on_error=1:detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-sanitize -R '^cact-(decoder|receive)$' --output-on-failure
~~~

テストを含めずにReleaseをビルドする場合のコマンド。

~~~sh
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF -DCMAKE_CXX_FLAGS='-Wall -Wextra -Wpedantic'
cmake --build build-release --parallel 4
~~~

## 既知の制約と未検証事項

- 再構築は接続の開始位置が与えられる合成入力を対象とする。保持範囲より古い再送は再出力しない。送出後に判明した競合は、すでに表示した履歴には遡及しない。
- `0x0277`、共通ヘッダー、チャンネルの対応は暫定。 `0x001F` と各私的通信の実プロトコルは未確定。翻訳の表示には固定訳を使った。
- 実ゲームとの重ね合わせ、実通信、ネイティブWaylandでのウィンドウマネージャーのドラッグ・最前面挙動、物理マウス、Qt 6.4実機は未検証。
- ウィンドウごとの位置、外観、フィルターの復元はロードマップの後続範囲。

## Batch 009の受信統合準備

合成セグメントを `ChatStream` に渡し、TCP再構築から共有履歴と翻訳要求までを通す回帰テストを追加した。欠落したまま切断したフレームは破棄し、再接続後は旧接続の遅着や再送を翻訳要求にしない。完成した同文の別フレームは別の履歴行と要求IDを持つ。パケット候補から出所を確認できないイベントは `Unverified` のまま履歴に渡す。

~~~sh
QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software \
  ./build/cact-overlay-test queuesOnlyCompleteSyntheticMessagesAcrossReconnect
~~~

テストの入力境界は接続ID、最初のシーケンス番号、合成ペイロード。実受信元からの接続識別、権限分離、プロセス間の受け渡しは後続の統合範囲とする。
