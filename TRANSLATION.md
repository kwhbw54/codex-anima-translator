# ローカル翻訳の合成統合

Batch 003は合成チャットの英語・韓国語から日本語への翻訳を対象とする。[#9 ローカル受信翻訳](https://github.com/kwhbw54/codex-anima-translator/issues/9)と[#20 複数表示での翻訳処理共有](https://github.com/kwhbw54/codex-anima-translator/issues/20)

## 起動

Ollamaをローカル専用モードで起動し、モデルを用意する。ここでは接続確認に使った `qwen2.5:1.5b` を指定する。[Ollamaのローカル専用モード](https://docs.ollama.com/faq#how-do-i-disable-ollamas-cloud-features)

~~~sh
# 端末1
OLLAMA_HOST=127.0.0.1:11434 OLLAMA_NO_CLOUD=1 ollama serve

# 端末2
OLLAMA_HOST=127.0.0.1:11434 ollama pull qwen2.5:1.5b
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
QT_LOGGING_RULES='cact.translation.info=true' \
  ./build/cact-overlay --ollama-model qwen2.5:1.5b --ollama-port 11434 --ollama-timeout-ms 8000
~~~

Ollamaを選んだ場合、英語と韓国語の合成メッセージ各1件が表示される。「合成メッセージを追加」で受信履歴を増やせる。原文が日本語の場合は推論を省く。モデルを指定しない通常起動では試験用の固定訳を使う。

翻訳を依頼するのは共有受信処理だけで、新しいウィンドウを開いても履歴の翻訳は再実行しない。Ollamaへ渡す受信データは本文に限る。翻訳先はアプリから `127.0.0.1` に固定し、プロキシやHTTPリダイレクトを使わない。Ollamaプロセス側のクラウド機能は上記のとおり無効化する。[Ollama Chat API](https://docs.ollama.com/api/chat)

推論は同時に1件。実行中と待機中を合わせて8件まで受け付け、入力本文はUTF-8で2 KiB、応答は16 KiB、生成は512トークンまでとする。既定の期限は待ち時間を含めて8秒。上限超過、応答異常、タイムアウト、サービス停止時は、その行に原文と失敗状態を表示する。訳文のみを表示する窓でも、失敗した行では原文を表示する。サービスが復旧した後の新着は通常どおり翻訳できる。

上のログ設定を指定すると、受付から完了までのミリ秒と結果が出力される。ログとウィンドウ設定に本文や訳文は書き込まない。

## 検証

Ubuntu 26.04.1、Qt 6.10.2、UID 1000で確認した。実モデルはOllama 0.40.15の一時コンテナで動かし、Ryzen AI Max+ 395のCPUのみ、6 CPU・8 GiBの制限、クラウド機能を無効にした状態で測定した。

| 対象 | 結果 |
| --- | --- |
| Debug／Release／ASan・UBSan | 各ビルド成功、CTestは各5/5合格。 |
| Qt GUI | Wayland・XWaylandでOllama関連テストは各12件合格。待機中のモデル更新、2窓と追加窓での結果共有、停止時の原文表示、復旧後の新着を確認。 |
| 応答の異常 | 欠落モデル、無効JSON、未完了応答、生成・応答サイズ上限、リダイレクトを失敗として処理。断続的に受信し続けている間も期限で打ち切り、キュー超過分はその場で失敗とした。 |
| 実モデルでの起動 | `qwen2.5:1.5b` の初回検証で、起動時の英語・韓国語は受信から2.19秒・2.98秒。韓国語の値には英語の処理を待つ時間を含む。2窓を復元した起動では2件のイベントに対し、Ollama側で2件のリクエストを確認した。 |
| 実モデルでの障害 | 起動時の2件とも、未導入モデルでは67〜68 ms、サービス停止後では78〜79 msで失敗を返した。サービスの一時停止中に期限を250 msに指定すると250〜251 msで打ち切り、再開後の起動では2件とも翻訳に成功した。 |

~~~sh
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build-release --parallel 4
ctest --test-dir build-release --output-on-failure

cmake -S . -B build-sanitize -G Ninja -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON \
  -DCMAKE_CXX_COMPILER=g++ \
  -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer'
cmake --build build-sanitize --parallel 4
ASAN_OPTIONS=halt_on_error=1:detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-sanitize --output-on-failure

GSETTINGS_BACKEND=memory QT_QPA_PLATFORM=wayland QT_QUICK_BACKEND=software ./build/cact-ollama-test -v1
GSETTINGS_BACKEND=memory QT_QPA_PLATFORM=xcb QT_QUICK_BACKEND=software ./build/cact-ollama-test -v1
/usr/lib/qt6/bin/qmllint src/ui/{Overlay,OverlaySettingsWindow,ChatList,ChatEntry}.qml
~~~

### モデルの比較

同じ `/api/chat` リクエスト形式で、モデルをアンロードした状態から英語1件を処理した。その後、ロード済みの状態で英語3件・韓国語3件を連続実行した。表の時間はクライアントで測ったHTTP往復時間、CPU時間はロード済み6件のコンテナ全体の合計、メモリはOllamaのロード済みモデル報告値。

| モデル | 初回 EN→JA | EN→JA 中央値 | KO→JA 中央値 | CPU時間 | メモリ |
| --- | ---: | ---: | ---: | ---: | ---: |
| `qwen2.5:1.5b` | 1.75秒 | 0.78秒 | 0.89秒 | 32.39秒 | 1,119 MiB |
| `qwen2.5:3b` | 2.60秒 | 1.08秒 | 1.00秒 | 40.32秒 | 2,068 MiB |

| 英語の合成入力 | 韓国語の合成入力 |
| --- | --- |
| The group is ready to leave at the next bell. | 준비되면 광장에서 만나요. |
| Wait at the north gate until the healer is ready. | 치유사가 준비될 때까지 북문에서 기다려 주세요. |
| Please bring two healing potions. | 회복 물약 두 개를 가져와 주세요. |

両モデルで集合の短文は意味が通じた。1.5Bでは英語の `healing potions` を「Healing ポテチ」、韓国語の「2個」を「二種類」と誤訳した。3Bでは英語の北門・治癒役の文に原文が混在し、韓国語では治癒役が省略された。1.5Bは接続確認用の例とし、品質評価の採用判定は保留する。

この比較は合成短文を対象とする。実ゲーム通信、GPU/NPUの負荷、長文・連続受信下の翻訳品質と遅延は未検証。
