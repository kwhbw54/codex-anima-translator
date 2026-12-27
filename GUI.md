# オーバーレイの起動と設定

#16と#18を対象とする。[追加設計決議001](DECISION-001.md)に沿って、合成チャットを一つの受信履歴に登録する。各ウィンドウは、その履歴に自身のチャンネル設定を適用する。合成入力のチャンネル名と表示色は試験用の表示属性で、通信上の値として扱わない。

## 起動と操作

[Batch 001の依存環境](POC.md#ビルドと起動)にQt Quick Dialogsを加える。Ubuntuでは `qml6-module-qtquick-dialogs` を使用する。

~~~sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
./build/cact-overlay
~~~

- 通常表示は枠なしで、マウスとキーボードは背面のアプリに届く。初期設定では背景と行の背景が透明で、原文と訳文はそれぞれ12px。チャンネル名、発言者、原文、訳文を縁取り付きで表示する。
- OSのタスクバーやウィンドウ一覧から「CACT · オーバーレイ 1 の設定」を開く。設定窓は各オーバーレイに1つあり、起動時は最小化される。原文・訳文それぞれのサイズ（8〜32px）と色、チャンネル、背景、最前面、新着追従を設定できる。
- 設定窓の「ドラッグで移動」を押すか、起動コマンドに `--move-overlay` を付けると、オーバーレイ上部に「ここをつかんで移動」が表示される。バーをつかみ、置きたい場所でマウスを離す。X11とXWaylandではそのままクリック透過に戻り、位置を保存する。「移動を終了」でも通常表示に戻れる。
- 「オーバーレイの位置・サイズを編集」を有効にし、上部のバーをドラッグして移動し、下部右側の操作部をドラッグしてリサイズする。設定窓を最小化するか閉じると通常表示に戻る。
- 「オーバーレイを追加」で同じ履歴を参照する別の窓を作る。編集中は履歴のスクロールができる。閲覧位置を保持し、編集中は最下部までスクロールすると、新着追従が有効な場合に追従を再開する。履歴モードは保存履歴を閲覧するため新着で移動しない。「最新へ」または End キーで履歴モードを終了してリアルタイム表示に戻り、新着追従が有効なら追従を再開する。合成モードでは設定窓から「合成メッセージを追加」できる。
- 「アプリを終了」で開いている窓と設定を保存する。「このオーバーレイを閉じる」で1窓を終了する。最後の1窓を閉じた場合は、次回向けにその窓の設定を保持する。

設定は通常 `~/.config/CACT/overlays.json` に保存する。既存プロファイルの背景不透明度を引き継ぎ、共通文字サイズを原文・訳文の両方に移行する。編集モードは起動のたびに解除する。読み書きの上限は2 MiB。

## 暫定OCRの再起動

X11かXWaylandで、ゲームの左下に一般チャットが見える状態にする。Qtに加え、Ubuntuでは `libx11-dev`、`libxcomposite-dev`、`xdotool`、`python3-pil`、`tesseract-ocr` と日本語・英語・韓国語のTesseract言語パック（`tesseract-ocr-jpn`、`tesseract-ocr-eng`、`tesseract-ocr-kor`）を使う。

~~~bash
cmake -S . -B build-ocr -G Ninja -DCMAKE_BUILD_TYPE=Release -DCACT_BUILD_SCREEN_OCR=ON
cmake --build build-ocr --parallel 4
xdotool search --onlyvisible --name '^Codex Anima$' getwindowgeometry %@
~~~

使用するゲーム窓のID、左下の一般チャット欄のウィンドウ内座標、ローカル辞書のパスを指定する。下記の座標は3840×2160フルスクリーンで確認した例。ゲームの解像度やチャット欄の位置が変わった場合は調整し、入力欄、パーティー欄、行末の翻訳アイコンを範囲から外す。[Ollamaの準備](TRANSLATION.md#起動) · [ローカル辞書](DICTIONARY.md)

~~~bash
set -o pipefail
python3 -B tools/screen_chat_ocr.py --capture ./build-ocr/cact-window-region \
  --window "$game_window_id" --region 3 1970 332 177 |
  QT_QPA_PLATFORM=xcb ./build-ocr/cact-overlay --receive-ocr-stdin --game-window "$game_window_id" \
    --ollama-model qwen2.5:3b --dictionary "$local_dictionary"
~~~

Ollamaの既定以外のポートを使う場合は `--ollama-port` を指定する。停止は設定画面の「アプリを終了」、または起動した端末で `Ctrl+C`。ゲームを再起動した場合は窓IDを取り直す。ゲーム窓の切り出しとOCR結果はパイプとメモリで処理する。

### 範囲を選んで翻訳する

ゲームを前面にしたまま `Ctrl+Enter` で送信用翻訳を開き、「範囲選択」を押して読みたい部分をドラッグする。選択した範囲は1回だけ読み取り、原文と日本語訳を別窓に表示する。選択できる大きさは最大4096×2304ピクセル。認識した文字がUTF-8で2048バイトを超えたら、範囲を分けて読み取る。一般チャットの連続読み取りは従来どおり最大1280×512ピクセル。

独自のTesseractを使う場合は、起動前に `CACT_OCR_TESSERACT` に実行ファイル、`CACT_OCR_TESSDATA` に言語データのディレクトリを指定する。繁体字中国語の言語データ（`chi_tra`）があれば範囲選択にも使う。

一般のラベルを2回の読み取りで同じように認識した行を受け付ける。発言者を読めなければ「発言者不明」と表示する。一般と確認できない行は取り込まない。画面から同じ文字列しか見えない場合、再送や完全に同じ行の追加を識別できないことがある。英字主体とハングル主体をそれぞれ英語・韓国語としてローカル翻訳し、その他は原文を表示する。数量と訳文の文字種は既存の検証を通す。

## Batch 012の検証

| 環境 | 確認結果 |
| --- | --- |
| 3840×1600の仮想X11、Openbox | 文字以外の画素の透過と、背面の試験ウィンドウにマウス入力が届くことを確認。設定窓から編集モードに切り替え、ドラッグで移動・リサイズし、設定を閉じて通常表示に戻した。 |
| 実ゲーム、XWayland、3840×2160フルスクリーン | 通常表示のCACT起動時にゲームのフォーカスを維持。枠なしのCACTのウィンドウは空の入力領域を持ち、履歴が空のときの画素はすべて完全透過だった。 |
| Debug・Release・ASan/UBSan | パケットプローブを有効にした各構成でCTest 13/13。共有履歴、独立した文字サイズ・色の保存、編集解除、数量保護、文字種チェック、設定への本文混入防止を検証した。 |

実ゲーム上の3840×1600、ネイティブWaylandのウィンドウマネージャー上の編集操作は未検証。

## Batch 002の検証記録

Ubuntu 26.04.1 LTS、Qt 6.10.2、UID 1000で確認した。

| 検証 | 結果 |
| --- | --- |
| ビルドと自動テスト | Debug／Releaseビルド成功。CTest 4/4合格。GCCのASan・UBSanを有効にしたCTestも4/4合格。 |
| 独立した設定と新着追従 | 2窓でチャンネル・色・原文表示を別々に設定できた。履歴を閲覧中の窓は位置を維持し、追従中の窓は新着を表示した。履歴上限100件で古い行が入れ替わる場合にも確認した。 |
| Qt GUIテスト | GNOMEのWaylandとXWayland上で、フィルター、新着追従、設定の保存と復元、明示終了時の全窓保存のテストが合格した。 |
| X11の実行ファイル | Xvfb＋Openboxでフィルターと原文表示を切り替え、2窓のサイズ・位置と設定を終了後に復元した。クリック透過で上側の窓を通って下側の窓にクリックが届き、設定窓を閉じて透過が解除されることも確認した。 |
| 私的通信の合成テスト | 原文・訳文・識別子に使った合成マーカーが、設定ファイル、`XDG_CACHE_HOME` 内のファイル、プロセスの出力にないことを確認した。 |
| QML | `qmllint` は警告なし。 |

~~~sh
GSETTINGS_BACKEND=memory QT_QPA_PLATFORM=wayland QT_QUICK_BACKEND=software \
  ./build/cact-overlay-test -v1
GSETTINGS_BACKEND=memory QT_QPA_PLATFORM=xcb QT_QUICK_BACKEND=software \
  ./build/cact-overlay-test -v1
/usr/lib/qt6/bin/qmllint src/ui/{Overlay,OverlaySettingsWindow,ChatList,ChatEntry}.qml
~~~

## プラットフォームの制約

- X11では保存した位置とサイズを復元する。画面構成が変わった場合は利用可能な画面に収まるよう調整する。ネイティブWaylandではサイズを復元し、配置はコンポジターに委ねる。最前面とクリック透過のコンポジター上の挙動は環境に依存する。[Qt QWindow](https://doc.qt.io/qt-6/qwindow.html#startSystemMove)
- OCRには対象ゲーム窓がX11/XWayland上で見えることと、コンポジターのXComposite Named Pixmapが必要。Qt 6.4での実機動作は未検証。
