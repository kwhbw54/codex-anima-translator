# ローカル翻訳の合成統合

Batch 003は合成チャットの英語・韓国語から日本語への翻訳を対象とする。[#9 ローカル受信翻訳](https://github.com/kwhbw54/codex-anima-translator/issues/9)と[#20 複数表示での翻訳処理共有](https://github.com/kwhbw54/codex-anima-translator/issues/20)

## v0.3.0の翻訳方向の拡張案

[仕様書](doc/spec-v0.3.0.md)で、受信の日本語固定を優先言語へ、送信用の日本語入力固定を利用者の言語へ拡張する案を扱う。UIの英語基準と、モデルへの宛先言語・辞書ヒント・出力検証を区別し、正常な非日本語訳を日本語専用の判定で拒否しない。日本語専用の翻訳指示も宛先に応じて適用し、MMORPGの共通文脈を維持する。

言語変更と辞書更新で過去の本文を自動再送しない。新着フィルタ、ローカル専用の外部転送禁止、Privateの毎回の送信確認と独立した履歴保存設定を維持する。この節は承認待ちの次版案で、以下の現行版の起動・検証結果をv0.3.0の検証済み結果として流用しない。

## 起動

Ollamaをローカル専用モードで起動し、暫定モデル `qwen2.5:3b` を用意する。[Ollamaのローカル専用モード](https://docs.ollama.com/faq#how-do-i-disable-ollamas-cloud-features)

~~~sh
# 端末1
OLLAMA_HOST=127.0.0.1:11434 OLLAMA_NO_CLOUD=1 ollama serve

# 端末2
OLLAMA_HOST=127.0.0.1:11434 ollama pull qwen2.5:3b
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
cact_dictionary=/path/to/local-dictionaries/terms-v1.sqlite
./build/cact-overlay --ollama --dictionary "$cact_dictionary"
~~~

Ollamaを選んだ場合、英語と韓国語の合成メッセージ各1件が表示される。オーバーレイの初期設定では原文と訳文を併記する。「合成メッセージを追加」で履歴を増やせる。原文が日本語の場合は推論を省く。別モデルは `--ollama-model 名前` で指定する。翻訳オプションなしの通常起動では試験用の固定訳を使う。辞書の準備は[SQLite用語辞書の手順](DICTIONARY.md)を参照する。

Linuxで既存のDockerコンテナを使う場合は、起動のたびに次の手順でポートを取得する。対象は名前が `cact-` で始まり、`ollama serve` を実行し、`11434/tcp` だけを `127.0.0.1` に公開するコンテナ。停止中なら指定したコンテナを起動する。動的割り当ての場合は再起動でポートが変わることがある。下記のコンテナ名とモデル名は手元のものに合わせる。

~~~sh
port=$(python3 tools/ollama_runtime.py cact-ollama) &&
    ./build/cact-overlay --ollama --ollama-port "$port" --ollama-model qwen2.5:3b --dictionary "$cact_dictionary"
~~~

翻訳を依頼するのは共有受信処理だけで、新しいウィンドウを開いても履歴の翻訳は再実行しない。Ollamaへ渡す受信データは本文に限る。翻訳先はアプリから `127.0.0.1` に固定し、プロキシやHTTPリダイレクトを使わない。Ollamaプロセス側のクラウド機能は上記のとおり無効化する。[Ollama Chat API](https://docs.ollama.com/api/chat)

推論は同時に1件。実行中と待機中を合わせて8件まで受け付け、入力本文はUTF-8で2 KiB、応答は16 KiB、生成は512トークンまでとする。Ollamaの既定の期限は待ち時間を含めて20秒。訳文を取得できなかった場合は、訳文のみを表示する窓でも原文を表示する。

受信チャットでは[辞書の短縮表示とユーザー設定](DICTIONARY.md#英語のチャットスラング)を除き、翻訳モデルに本文を渡す。パーティー募集の人数・難易度やスラングの意味はモデルが判断する。アプリは通信失敗、空応答、長さの上限、明らかな異言語・原文の繰り返しや解説文を確認する。日本語訳に外国語の名前や顔文字が混じっても、その部分を置換しない。数量の不一致は本文を含まない診断ログに警告を出す。数量が一致しない場合も、判定できない場合も、訳文をそのまま表示し、再送しない。

`QT_LOGGING_RULES='cact.translation.info=true'` を指定すると、受付から完了までのミリ秒と結果が出力される。ログとウィンドウ設定に本文や訳文は書き込まない。

### ローカル専用モード

[起動と設定](README.md#ゲーム中にローカルllmで翻訳する) は両OSで共通。従来のOllama優先・クラウド復旧設定を残したまま、切り替え後の選択中の新着チャットを短文の辞書照合、ローカル推論の順で処理する。送信用翻訳も同じ接続を使う。切り替え時に待機中の翻訳を取り消し、切り替え先に以前の本文を再送しない。履歴のバックグラウンド再翻訳と韓国語の再推論は停止する。

llama.cpp と Strata は `/v1/chat/completions`、Ollama は `/api/chat` に接続する。ポートのみ可変でプロキシやリダイレクトは使わない。クラウドの認証情報は渡さない。1件ずつ処理し、実行中を含め最大8件、通常のチャットは待機込み8秒、出力は最大192トークン。用語辞書から一致する訳語だけを渡す。途中終了や解釈できない応答は破棄し、受信文には異言語や解説文のチェックを適用する。

`cact-local-chat` は3エンジンの形式、設定復元、待機中の切り替え、合成サーバーとの往復を検証する。実測では同じ合成文で初回と2回目以降を分け、モデル名・量子化・スレッド数を結果に添える。モデルファイルのサイズとは別にプロセスのメモリ使用量を記録する。

### Linux・WindowsでGeminiを選択する

「翻訳サービス連携」→「Gemini API」でキーを設定すると、短文の辞書照合の後に選択したモデルを直接使う。既定は `gemini-3.5-flash-lite`。フィルタで選択した新着チャットと利用者が翻訳を依頼した送信用の下書きが対象で、Windowsでは範囲翻訳にも使う。用語辞書と日本語訳の検証処理はChatGPTと共用する。モデルは保存キーごとに復元する。

キーはGoogleの固定HTTPSエンドポイントに `x-goog-api-key` ヘッダーで渡す。認証拒否時はそのキーの使用を止める。利用上限、通信失敗、途中で切れた応答では原文を残す。キーの保存は任意で、保存しないときは次回起動時に以前の保存設定に戻る。

### 新着の表示と翻訳対象（v0.2.0）

初回は全チャンネルがオン。各オーバーレイが表示するチャンネルの和集合を、辞書照合・言語判定の前に適用する。クラウドでもローカルでも、受信元を確認したPT・ギルド・ささやき・個別チャットが対象に含まれる。旧版のキー・アカウント・ローカルモデル別の許可設定は使用しない。

フィルタ変更や画面の開閉で対象から外れた待機中の翻訳は取り消す。送信済みの本文は取り消せない。送信者欄、過去ログ、メール、フレンドの個人チャット専用画面で手動入力・範囲選択した内容は新着チャットのクラウド翻訳には含めない。

パケットで受信した1対1ミニチャットは「個別チャット」のフィルタに従う。「ささやき」の選択状態はミニチャットに影響しない。複数画面で選んでも翻訳は1回だけ行う。辞書照合、翻訳、表示、履歴保存には末尾の `/Mini` を取り除いた本文を使う。

### Linux版でOllamaを優先し、失敗時にChatGPTかGeminiを使う

Geminiでは「受信チャットはOllamaを優先し、失敗時にGeminiで翻訳」を有効にする。既定はGeminiへの直接送信で、設定は保存キーごとに保持する。配布版でOllamaを使うときは `./CACT --ollama-model モデル名` で起動する。モデル名を指定しないときは従来どおり `--no-ollama` で起動する。切り替え前の失敗や待機中の本文を新しい連携先へ転送しない。対象はフィルタで選択した新着チャットに限り、送信用の下書きは直接Geminiを使う。

設定画面でChatGPTを連携しておく。起動時に保存済みの設定を復元し、短文の辞書照合、Ollama、連携済みのOpenAIの順に試す。Ollamaが停止中、モデルが未配置、または空応答や解説文などで翻訳に失敗した場合も、選択中の新着チャットの本文だけを連携先に送る。通常の起動では、Ollamaが復旧すると次の新着から再びローカル翻訳を優先する。過去ログ、送信用の下書きは、この切り替えの対象外。

Linux の受信モードで `cact-overlay` に `--ollama-keep-loaded` と `--openai-fallback` を指定すると、起動と並行して Ollama にモデルの常駐を依頼する。ロード中の選択中の新着チャットは辞書照合後、連携済みの ChatGPT または OpenAI API で直接翻訳する。指定モデルのロード完了後は次の新着から Ollama を優先し、翻訳中の本文は送り直さない。履歴の再翻訳はロード完了まで待機する。ローカル専用と Gemini を選択した状態で起動した場合、この事前ロードは行わない。

事前ロードは翻訳とは別に1回120秒まで待つ。失敗時は2秒後から間隔を倍にして再試行し、間隔の上限は60秒とする。診断ログの `Ollama preload started`、`Ollama preload complete`、`Ollama preload failed` で進行を確認できる。

受信用の `--receive-public-chat-stdin` または `--receive-ocr-stdin` で、Dockerの接続先を特定できないときは、Ollama関連の引数を外して `--no-ollama` を指定する。その起動中はローカル推論を省き、短文の辞書と設定済みの連携を使う。`--no-ollama` 単独では外部送信を有効にしない。`--openai-fallback` を付けると、未連携のときに連携画面を開く。

認証情報を自動復元・更新している間にローカル推論に接続できなかった新着は最大8件をメモリ内で待機させる。通信障害などで有効な認証情報がない場合は2秒、5秒、15秒後の順に再試行する。再認証や権限の確認が必要な場合は連携画面を表示する。手動ログイン後にそれ以前の未訳履歴を外部へ送り直すことはない。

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

## Batch 005 の数量照合（当時の仕様）

ここから先の評価結果は、数量照合で訳の採否を決めていた時点の記録。現在の受信処理では、数量照合は診断にのみ使う。

英語・韓国語の受信メッセージは、共有履歴に日本語の訳文を反映する直前に、原文と訳文の数量と助数詞系列を出現順で照合する。「個・本・つ」は個数として扱い、「種・種類」と区別する。個数の違い、数量の追加・脱落、訳文に残った韓国語の数量表現などで一致を確認できない行は、既存の翻訳失敗状態で原文を表示する。韓国語から日本語へのOllamaリクエストには、数量も訳し、個数と種類数を区別するよう指示する。

認識対象は算用数字、英語・韓国語の基本数詞、十・百・千までの漢数字・漢数詞と日本語の一部の固有数詞。認識した範囲、小数、半数、序数などは照合不能として扱う。数量と助数詞系列の順序が変わった場合も原文表示に戻る。数量と品目の対応、文全体の意味や自然さは目視で確認する。[Unicode CLDRの韓国語数詞データ](https://github.com/unicode-org/cldr/blob/main/common/rbnf/ko.xml)

### 検証結果

同じ合成8ケースを `qwen2.5:1.5b`、Ollama 0.40.15、CPU 6・8 GiB、クラウド機能無効で評価した。評価器は訳文を保持して、用語・数量の必須条件に加えて数量照合結果を `quantity_guard` に出力する。オーバーレイは照合に通った訳文を表示する。[合成辞書と評価の起動手順](DICTIONARY.md#起動と評価)

| 条件 | 英語→日本語 | 韓国語→日本語 | 必須条件達成 |
| --- | ---: | ---: | ---: |
| 辞書なし | 0/4 | 0/4 | 0/8 |
| 辞書あり | 4/4 | 3/4 | 7/8 |

Batch 004の辞書ありは6/8。今回の辞書ありでは「두 개」のケースが数量条件を満たし、「세 개」のケースは数量表現が原語のまま残ったため照合不能になった。今回は同じ8件の必須条件に数量照合を加えて集計した。

Ubuntu 26.04.1、Qt 6.10.2で、Debug・Release・ASan/UBSanのCTestは各8/8。Wayland・XWayland上のOllama連携テストは各14件合格。合成HTTP応答で、訳文のみを表示する設定でも、数量を検証できない行では原文が表示され、その後の正常な訳文は表示できることを確認した。

~~~sh
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
QT_QPA_PLATFORM=wayland QT_QUICK_BACKEND=software ./build/cact-ollama-test
QT_QPA_PLATFORM=xcb QT_QUICK_BACKEND=software ./build/cact-ollama-test
~~~

## Batch 007の実用語辞書評価

従来の合成8件に加え、図鑑1.0.62の辞書から選んだ消耗品・地名・スキル名を使って、英語・韓国語各6件の合成文を作った。各言語は持参・不足・置き場所の数量付き3件と、待機・集合・スキル使用の禁止の3件。用語は引用符で示し、参照訳、数量違いなどの既知の誤り、名称や指示を確認する正規表現を設定した。図鑑の名称を含むケースファイルと辞書はローカルに保管した。[図鑑CSVからの書き出し](DICTIONARY.md#図鑑csvからの書き出し)

評価器の `--cases` は[既存の合成ケース](fixtures/translation_quality.json)と同じ形式のローカルJSONを256 KiB・64件まで読み込む。モデルを指定すると各ケースの言語、完了、所要時間、必須条件、数量照合結果、辞書ヒント件数を JSON Lines で出力する。出力にケースID、本文、訳文、チェック名を含めない。内蔵ケースには `--metrics-only` で同じ形式を選べる。

- `checks_passed` は訳文がすべての必須項目に一致したことを示す。`passed` は必須項目と数量照合を両方通った場合に成立する。
- 作動率は完了件のうち `quantity_guard` が `mismatch` または `unverifiable` になった割合。原文表示に戻る件を数え、推論の失敗は別に集計する。
- ヒントあり件数は `hints` が1以上の件。応答時間はCACTからローカルOllamaへの逐次リクエストの所要時間。p95は所要時間を昇順に並べ、件数の95%を切り上げた順位の値を使う。

Ollama 0.40.15の一時コンテナをCPUのみ・6 CPU・8 GiB・クラウド無効で実行した。各モデルをロードしてから、辞書なし・ありを各3回ずつ測定した。2巡目は辞書とケースセットの実行順を逆にし、ロード用のリクエストは集計から除いた。

~~~sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure

cact_cases=/path/to/local/glossary-cases.json
cact_dictionary=/path/to/local/terms.sqlite
cact_model=qwen2.5:1.5b
# ロード後に実行し、同じ4条件を qwen2.5:3b でも測定する
./build/cact-translation-quality --ollama-model "$cact_model" --metrics-only
./build/cact-translation-quality --ollama-model "$cact_model" --metrics-only --dictionary "$cact_dictionary"
./build/cact-translation-quality --ollama-model "$cact_model" --cases "$cact_cases"
./build/cact-translation-quality --ollama-model "$cact_model" --cases "$cact_cases" --dictionary "$cact_dictionary"
~~~

### 測定結果

Qt 6.10.2のRelease評価器で全240リクエストが完了した。Ollamaのモデルダイジェストは1.5Bが `65ec06548149`、3Bが `357c53fb659c`。以下の件数は各条件3回の合計で、原文表示は数量保護の不一致と照合不能を合わせた件数。

| 実用語入り12ケース | 辞書 | EN→JA | KO→JA | 必須条件・数量照合を通過 | 応答時間の中央値 / p95 | 原文表示（不一致 / 照合不能） |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| `qwen2.5:1.5b` | なし | 0/18 | 0/18 | 0/36 | 990 / 1,695 ms | 12/36（1 / 11） |
| `qwen2.5:1.5b` | あり | 15/18 | 3/18 | 18/36 | 999.5 / 1,686 ms | 9/36（9 / 0） |
| `qwen2.5:3b` | なし | 0/18 | 0/18 | 0/36 | 1,643 / 2,516 ms | 6/36（0 / 6） |
| `qwen2.5:3b` | あり | 15/18 | 12/18 | 27/36 | 1,418.5 / 2,668 ms | 3/36（0 / 3） |

両モデルとも辞書ありの36件全件にヒントが付いた。3Bで増えた合格9件はすべて韓国語。辞書ありで原文表示になった件はいずれも韓国語の数量付きケースで、同ケース9回のうち1.5Bは9回、3Bは3回で作動した。

| 従来の合成8ケース | 実用語辞書 | 必須条件・数量照合を通過 | ヒントあり | 応答時間の中央値 / p95 | 原文表示（不一致 / 照合不能） |
| --- | --- | ---: | ---: | ---: | ---: |
| `qwen2.5:1.5b` | なし | 0/24 | 0/24 | 705 / 1,105 ms | 9/24（3 / 6） |
| `qwen2.5:1.5b` | あり | 0/24 | 6/24 | 788.5 / 1,203 ms | 9/24（3 / 6） |
| `qwen2.5:3b` | なし | 0/24 | 0/24 | 1,646 / 2,568 ms | 6/24（0 / 6） |
| `qwen2.5:3b` | あり | 0/24 | 6/24 | 1,799 / 2,832 ms | 5/24（0 / 5） |

従来の合成ケースに含まれる架空の名称は実用語辞書の収録対象外。Batch 005の7/8は、これらの名称を収録した合成辞書を使った結果。

Debug・Release・ASan/UBSanのCTestは各9/9。追加テストはローカルケースのサイズ上限、本文やIDを含まない出力、数量不一致・照合不能・HTTP失敗の区別を合成応答で確認した。元CSV・辞書・ケースファイルのSHA-256をローカルに記録し、同じCSVから別ファイルへ再生成した辞書の一致も確認した。

測定は選定した短い合成文の必須条件に限る。実ゲーム通信、長文、連続受信時の負荷、GPU・NPUの応答時間は未検証。採用モデルは保留する。

## Batch 008の意味保持評価

`tools/summarize_translation_quality.py` は、評価器のJSON Linesを全体と言語別に集計する。所要時間の中央値とnearest-rank p95は完了した応答から求める。数量保護作動率は `(mismatch + unverifiable) / completed`。未完了は別に数え、完了件が0なら所要時間と作動率は `null` とする。入力は1行128 KiB、合計64 MiB・10万件まで。

`--grouped-runs` は、1回分の評価結果を `model`、`suite`、`dictionary`、`repeat`、`metrics`（評価器の各行の配列）で包んだJSON Linesを読む。同じモデル・ケースセット・辞書条件の反復を束ねて、全応答から中央値とp95を求める。Batch 007のローカル記録をこの形式で再集計し、240件・8条件で合格件数、数量保護の件数、中央値、p95が前回の値と一致した。

[意味保持の合成ケース](fixtures/translation_semantics.json)は、門を開ける・旗を動かす・ランタンを使う、という3つの指示を肯定形と禁止形で対にした英語6件・韓国語6件。 `polarity` は要求と禁止、`action` は求められた動作、`target` は対象名を確認する。両方の指示が混在した訳や誤った対象を併記した訳も既知の誤訳として検証する。`known_errors` の `{"text": ..., "misses": ...}` は、指定のチェックがその訳文を実際に拒否することまで確認する。

メトリクスの `semantic` にはこの3種類の判定だけを出力する。応答が未完了のときは `null` として採点済み件数から除く。パターンは合成ケースの語彙と短い指示に合わせており、用例ごとに指定した同義表現を受け付ける。オーバーレイの原文表示は既存の数量保護と翻訳要求の結果に従う。

~~~sh
cact_batch007_metrics=/path/to/local/batch-007/metrics.jsonl
python3 tools/summarize_translation_quality.py --grouped-runs "$cact_batch007_metrics"

cact_semantic_dir=$(mktemp -d)
cact_cases=fixtures/translation_semantics.json
cact_eval=./build/cact-translation-quality
cact_summary=tools/summarize_translation_quality.py
cact_model=qwen2.5:1.5b

python3 tools/export_dictionary.py --output "$cact_semantic_dir/terms.sqlite" fixtures/translation_semantics_terms.csv
"$cact_eval" --cases "$cact_cases"
"$cact_eval" --ollama-model "$cact_model" --cases "$cact_cases" > "$cact_semantic_dir/without.jsonl"
"$cact_eval" --ollama-model "$cact_model" --cases "$cact_cases" \
  --dictionary "$cact_semantic_dir/terms.sqlite" > "$cact_semantic_dir/with.jsonl"
python3 "$cact_summary" "$cact_semantic_dir/without.jsonl"
python3 "$cact_summary" "$cact_semantic_dir/with.jsonl"
~~~

測定はロード済みの `qwen2.5:1.5b` と `qwen2.5:3b` を順次使い、各辞書条件を3回実行した。Ollama 0.40.15をCPUのみ・6 CPU・8 GiB・クラウド無効で動かし、2巡目は辞書条件の実行順を逆にした。初回の合成訳を点検して「開け。」や「旗を運んでください」など条件を満たす表現を参照訳に加え、確定したケースで全条件を再測定した。

### 測定結果

再測定の144件はすべて完了した。表は各条件36件の集計で、総合は否定・行動・対象と数量照合をすべて通過した件数。作動は数量保護による原文表示への切り替え判定。

| モデル | 合成辞書 | 肯定・禁止 | 行動 | 対象 | 総合 | 中央値 / p95 | 作動 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `qwen2.5:1.5b` | なし | 17/36 | 24/36 | 3/36 | 3/36 | 385 / 503 ms | 8/36 |
| `qwen2.5:1.5b` | あり | 30/36 | 33/36 | 33/36 | 30/36 | 398.5 / 494 ms | 0/36 |
| `qwen2.5:3b` | なし | 17/36 | 23/36 | 9/36 | 3/36 | 707.5 / 1,299 ms | 0/36 |
| `qwen2.5:3b` | あり | 26/36 | 32/36 | 30/36 | 21/36 | 797 / 981 ms | 0/36 |

辞書ありでは英語の総合が両モデル15/18、韓国語が1.5Bで15/18、3Bで6/18だった。辞書なしの1.5Bでは、原文に数量がないケースに対して数量不一致6件と照合不能2件を検出した。また、この条件の対象名通過数は同じ対象名ルールで初回12/36、再測定3/36となり、測定間で差が出た。

Batch 007では実用語のケースで3Bが上回り、今回は短い指示で1.5Bが上回った。モデルの正式採用は保留する。Debug・Release・ASan/UBSanのCTestは各11/11。既知の誤訳が指定項目で落ちること、未完了の集計、nearest-rank p95、同じ反復の二重計上の拒否を合成データで確認した。

## Batch 009の未使用ケース評価

[未使用の合成16ケース](fixtures/translation_holdout.json)は英語・韓国語各8件。ベルが鳴るまでの禁止と合図後の指示、複文中の動作と対象の対応、別の持ち物への置き換え、数量と置き場所を扱う。既存の肯定・禁止、行動、対象名の判定に加え、必要なケースで条件・場所・対象との対応・数量を確認する。参照訳と、指定項目で落ちる既知の誤訳はモデルを使わずに検証する。

ケース・採点規則・[合成辞書の入力](fixtures/translation_holdout_terms.csv)を最初のモデル要求の前にコミットする。1.5Bと3Bの辞書なし・ありを、各4反復、各反復16件で比較する。ケースの順序は固定し、反復ごとにモデルと辞書条件の実行順を逆にする。各モデルの測定前にロード用リクエストを1件送り、集計から除外する。比較値は確定した16ケースに対する必須条件の達成を表す。

集計器の `--grouped-runs` は従来の全体・言語別集計に加え、反復番号順の `repetitions` と、反復ごとの合格件数の範囲 `passed_min`・`passed_max` を出す。各反復には総数・完了・合格・中央値・p95を記録する。Batch 007の240件とBatch 008の144件で、追加前の全体・言語別集計を再現した。

~~~sh
cact_holdout_dir=$(mktemp -d)
cact_model=qwen2.5:1.5b
python3 tools/export_dictionary.py --output "$cact_holdout_dir/terms.sqlite" fixtures/translation_holdout_terms.csv
./build/cact-translation-quality --cases fixtures/translation_holdout.json
./build/cact-translation-quality --ollama-model "$cact_model" --cases fixtures/translation_holdout.json \
  --dictionary "$cact_holdout_dir/terms.sqlite" > "$cact_holdout_dir/metrics.jsonl"
python3 tools/summarize_translation_quality.py "$cact_holdout_dir/metrics.jsonl"
# 反復をモデル・ケースセット・辞書条件別に包んだローカル記録を再集計する
cact_grouped_metrics=/path/to/local/batch-009/metrics.jsonl
python3 tools/summarize_translation_quality.py --grouped-runs "$cact_grouped_metrics"
~~~

### 固定ケースの測定結果

ケースと採点規則の固定コミットは `baf47480c298df710607ec4d1e60ad424e9b1b29`。測定前後でケース・合成辞書・評価器のSHA-256が一致した。Ollama 0.40.15をローカルのCPUのみ・6 CPU・8 GiB・クラウド無効で動かし、256件がすべて完了した。表の原文表示は数量照合の不一致と照合不能を合わせた件数。

| モデル | 合成辞書 | EN→JA | KO→JA | 総合 | 反復順の合格数（最小〜最大） | 中央値 / p95 | 原文表示 |
| --- | --- | ---: | ---: | ---: | --- | ---: | ---: |
| `qwen2.5:1.5b` | なし | 0/32 | 0/32 | 0/64 | 0, 0, 0, 0（0〜0） | 698 / 987 ms | 8/64 |
| `qwen2.5:1.5b` | あり | 6/32 | 0/32 | 6/64 | 2, 1, 2, 1（1〜2） | 807.5 / 1,075 ms | 2/64 |
| `qwen2.5:3b` | なし | 0/32 | 0/32 | 0/64 | 0, 0, 0, 0（0〜0） | 1,479 / 1,898 ms | 10/64 |
| `qwen2.5:3b` | あり | 0/32 | 4/32 | 4/64 | 1, 1, 1, 1（1〜1） | 1,578 / 2,492 ms | 4/64 |

辞書ありの両条件で64件すべてに用語ヒントが付いた。対象名は1.5Bで58/64、3Bで52/64が通過し、肯定・禁止はそれぞれ19/64と20/64だった。1.5Bの辞書ありでは、同じ16ケースのうち1ケースの総合合否が反復間で変わった。

測定後に公開の合成5ケースを各モデルで追試した。禁止の逆転や動作の取り違えを確認したほか、「テーブルに置き、……戻ってください」のような表現も、場所の明示と動詞形の条件により未達になることを確認した。集計は固定したルールへの合格件数を示す。採用モデルは保留する。

Debug・Release・ASan/UBSanのCTestは各12/12。[合成の再接続テスト](POC.md#batch-009の受信統合準備)で、欠落や再送を翻訳要求から分離する受信側の契約も確認した。
