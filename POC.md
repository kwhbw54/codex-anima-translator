# 初期PoCのビルドと検証

CACT-03 と CACT-05 を対象とする。起動時に英語・韓国語・日本語の合成チャット36件を生成し、デコードした名前と原文を固定の訳文サンプルとともに表示する。表示履歴はメモリ上の直近100件に制限する。

## Ubuntuでの起動

C++20、CMake 3.21以上、Qt 6.4以上が必要。Ubuntuでビルド・実行に使うパッケージは次のとおり。

~~~sh
sudo apt install build-essential cmake ninja-build qt6-base-dev qt6-declarative-dev \
  qt6-declarative-dev-tools qt6-qpa-plugins qt6-wayland fonts-noto-cjk \
  qml6-module-qtqml qml6-module-qtqml-models qml6-module-qtqml-workerscript \
  qml6-module-qtquick qml6-module-qtquick-window qml6-module-qtquick-controls \
  qml6-module-qtquick-templates
~~~

リポジトリのルートで、一般ユーザーとして実行する。

~~~sh
cmake -S . -B build -G Ninja
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
./build/cact-overlay
~~~

タイトルバーをドラッグして移動し、窓の縁をドラッグしてリサイズする。ホイールまたは右側のスクロールバーで履歴を送る。閉じるボタンで終了する。最前面表示の扱いはウィンドウシステムに依存する。[Qt のウィンドウフラグ](https://doc.qt.io/qt-6/qt.html#WindowType-enum)

## デコーダーの動作

- 暫定の6バイトLEヘッダーを使う。検証を通過した `0x0277` 候補の名前と本文だけを共通チャットイベントとして渡す。`0x001F` は他の未知opcodeと同じ扱いで、種別は未確定。
- ボディ上限は64 KiBで、デコーダーが保持する領域はヘッダー込みで65,542バイト。受け取ったチャンクの大きさにかかわらず、1フレーム分ずつ処理する。
- 未知opcodeや不正なボディは、候補ヘッダーで示されたフレーム末尾まで消費してから次へ進む。上限超過では境界の推測を避けるため、入力の処理を停止する。
- 切断時は `finish()` が不足バイトを通知して次のストリームに備える。タイムアウトなどで入力を破棄する呼び出し元は `reset()` を使う。宣言長が合い、有効なUTF-8であれば空フィールドも受理する。

## 検証結果

2026-12-08 JST。Ubuntu 26.04.1 LTS x86_64、Linux 7.0.0-44-generic、Clang 23.1.8、CMake 4.2.3、Qt 6.10.2。デスクトップは GNOME Shell 50.1 と XWayland 24.1.10。実行ユーザーの UID は1000。

| 対象 | コマンドと結果 |
| --- | --- |
| Linuxビルド | Ninja で Debug ビルドに成功。`-Wall -Wextra -Wpedantic` を指定してコンパイルした。 |
| デコーダー | `ctest --test-dir build -R '^cact-decoder$' --output-on-failure` に合格。固定LEバイト列、多言語UTF-8、1バイトずつの入力、連結フレームの全分割点、未知opcode、不正な長さ・末尾余剰・UTF-8、切断時の不足、上限とリセットを確認。 |
| オフスクリーン | `ctest --test-dir build --output-on-failure` は2/2合格。Qtテストで合成チャットの読み込み、履歴の上限、ホイールイベントとスクロールバー、窓のサイズ変更と座標変更を確認した。 |
| Wayland・XWayland上のQt自動テスト | 下記の `wayland` と `xcb` でいずれも合格。表示、Qtへ送ったホイールイベント、スクロールバーのクリック、リサイズを確認した。 |
| XWayland上の実行ファイル | `QT_QPA_PLATFORM=xcb QT_QUICK_BACKEND=software ./build/cact-overlay` で起動。`xdotool windowmove` と `xdotool windowsize` で位置の変化と460×440から360×310へのリサイズを確認。`xprop` で `_NET_WM_STATE_ABOVE` を確認し、合成チャットの英語・韓国語・日本語と固定訳の描画をウィンドウ画像で確認した。 |
| 既定設定での起動とQML検査 | `timeout --kill-after=2s 3s ./build/cact-overlay` は起動エラーの出力なく、確認用の時間制限で終了した。`/usr/lib/qt6/bin/qmllint src/ui/Overlay.qml` は警告なし。 |

デスクトップ上でQt自動テストを再実行するコマンド。

~~~sh
QT_QPA_PLATFORM=wayland QT_QUICK_BACKEND=software ./build/cact-overlay-test -v1
QT_QPA_PLATFORM=xcb QT_QUICK_BACKEND=software ./build/cact-overlay-test -v1
~~~

GCC 15.2.0 の AddressSanitizer と UndefinedBehaviorSanitizer を使ったデコーダーテストも合格した。制限環境では LeakSanitizer の終了時検査を実行できなかったため、通常の非特権環境で再実行して確認した。

~~~sh
cmake -S . -B build-sanitize -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_COMPILER=/usr/bin/g++ \
  -DCMAKE_CXX_FLAGS='-Wall -Wextra -Wpedantic -fsanitize=address,undefined -fno-omit-frame-pointer'
cmake --build build-sanitize --target cact-decoder-test --parallel 4
ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-sanitize -R '^cact-decoder$' --output-on-failure
~~~

物理マウスを使った手動操作、ネイティブWaylandでのタイトルバーによる移動と最前面表示、Xorg単独環境、ゲームに重ねた表示および実通信の解釈は未検証。XWaylandで `xdotool click 5` によるホイール注入も試したが、チャットの画面変化は確認できなかった。

## Workへの引き継ぎ

`git ls-remote --symref origin HEAD refs/heads/poc/initial` は `Repository not found` を返した。ローカルの `poc/initial` は履歴のない状態で、作業ツリーと適用用パッチに差分を残した。

Workでは認証済みのチェックアウトで `poc/initial` の起点を確認し、パッチを `git apply --check` で検査してから適用できる。ビルドとテストを再実行した結果をCACT-03、CACT-05のPRに添える。コミット、push、PR作成、マージの引き継ぎ先はWork。
