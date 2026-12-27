# Codex Anima Chat Translator (CACT)

Codex Animaのゲーム内コミュニケーションを翻訳するアプリ。一般、叫ぶ、全体、パーティー、ギルド、ささやきを優先し、表示対象を設定できる複数オーバーレイと、独立したメールビューアーを開発する。発信用の翻訳は、日本語から英語・韓国語への翻訳結果をプレイヤーが確認し、自分でゲーム内に送信する。

Linux版はUbuntuを優先し、C++20、Qt 6 / QML、libpcap、SQLiteを使う。翻訳バックエンドは交換可能で、OllamaとLocal AI Fabric（LAF）は任意。モデルは速度と品質を実測して決める。

よく使う英語の短い発言を `gg（おつ！）` や `ty（ありがと！）` と1行で表示します。短文辞書に一致した発言はこのPCだけで訳します。[スラング辞書の内容と変更方法](DICTIONARY.md#英語のチャットスラング)

## ライセンス・プライバシー

CACT独自コードは [GPLv3](LICENSE)（GPL-3.0-only）です。[依存ライブラリと対応ソース](THIRD_PARTY.md)・[プライバシーポリシー](PRIVACY.md)・[Code signing policy](CODE_SIGNING.md)。

## 正式版を入手する

[GitHub Releases の最新版](https://github.com/kwhbw54/codex-anima-translator/releases/latest) から自分の環境向けのファイルを選びます。Windows 11 x64 は `CACT-Windows-x64-Setup.exe`、Ubuntu 26.04 x86_64 は `CACT-Linux-x86_64.tgz` です。[v0.2.2 の変更点](doc/release-v0.2.2.md)・[v0.2.1 の変更点](doc/release-v0.2.1.md)・[v0.2.0 の変更点](doc/release-v0.2.0.md)

Linux は `tar -xzf CACT-Linux-x86_64.tgz` で展開して [CACT/doc/linux.html](doc/linux.html) の依存パッケージを導入し、`cd CACT` → `./CACT --setup` で翻訳サービスを設定します。ゲーム起動後は `./CACT` で X11 / XWayland 上の一般チャットを OCR で読み取ります。Linux 用のパケット受信ランチャーは含まれません。

## Windows版

Windows 11 x64 では ChatGPT、Gemini APIキー、ローカルLLMを選べます。全体・叫ぶ・PT・ギルド・ささやきの受信には、利用者が別途導入する[Npcap](https://npcap.com/#download)を使います。Npcap は独自ライセンスの外部ランタイム依存であり、CACT のソース・インストーラー・配布アーカイブには同梱せず、再配布や CACT の証明書による署名も行いません。利用者は公式サイトから入手し、[Npcap の利用条件](https://npcap.com/guide/#npcap-license)に従ってください。初期状態では全チャンネルがオンです。クラウド利用時にはPT・ギルド・ささやきの本文も送信対象です。翻訳しないチャンネルはすべてのオーバーレイでオフにしてください。

### インストールと使い方

[正式版の配布ページ](https://github.com/kwhbw54/codex-anima-translator/releases/latest) から `CACT-Windows-x64-Setup.exe` をダウンロードします。[使い方ガイド](doc/index.html)は `CACT-Windows-Guide.html` として単独でもダウンロードできます。v0.2.2 までの CACT インストーラは未署名です。v0.2.2 は SignPath Foundation の審査に先行する版で、署名工程は準備済みですが無効です。署名開始は別のリリースで明示し、開始後は署名・ライセンス検証を条件とします。入手元と `SHA256SUMS.txt` を確認してください。

インストール後はスタートメニューの「CACT デモ」でゲームなしの動作確認、「CACT」で通常起動、「CACT 使い方」で同梱の説明書を開けます。インストール先は既定で `%LOCALAPPDATA%\Programs\CACT` です。ゲームの受信には別途 Npcap、ローカル翻訳には別途エンジンとモデルが必要です。インストールだけでは受信やログインは始まりません。

### 認証だけを切り分ける場合

インストール先の `CACT-ChatGPT-Test.cmd` を開くと、テスト専用のプロファイルでChatGPT連携を確認できます。「ChatGPTで続ける」で対象のアカウントとワークスペースを選び、CACTに戻って「接続テスト」を押します。通常の「CACT デモ」は本体と同じ翻訳設定を使います。

認証コードの交換で `invalid_grant` が返ると、CACTは同じ登録を使って新しい認証リンクを一度だけ作ります。CACTに戻り、「既定のブラウザーで開く」または「リンクをコピー」で新しいリンクを開き、同じアカウントでログインしてください。以前のリンクは再利用できません。

ブラウザーに `3p_login_workspace_scope_denied` が出たら、登録に対応するアカウントとワークスペースを確認します。異なるアカウントを使う場合はCACTで認証をキャンセルし、登録済みの連携先を選ぶか「別のアカウントで連携」を押してください。認証とモデル取得が成功すると連携先が切り替わります。翻訳対象は登録先を切り替えても変わりません。通常起動と接続テストは設定と認証情報を共有しません。

認証で止まった場合は、CACTの版、ChatGPTのプラン、表示されたエラーコードとリクエストIDをお知らせください。テスト専用の診断ログは `%LOCALAPPDATA%\CACT-Windows-Prototype\chatgpt-test\cact.log` にあります。

サポートには必要なエラー行だけを共有してください。認証リンク、認証コード、トークン、アカウント情報は共有しないでください。ブラウザーだけに表示され、CACTに返らなかったエラーはログに記録できません。

### Windows x64で認証機能をビルドする

Windows CIと同じ構成でビルドするには、CMakeに `-DCACT_BUILD_CHATGPT_PROTOTYPE=ON -DCACT_BUNDLE_WINDOWS_AUTH=ON` を指定します。初回ビルドで組み込み版Python、PyJWT、cryptographyと依存パッケージを取得し、[固定したSHA-256](cmake/windows_auth.cmake)を照合して実行ファイル横の `python` に展開します。認証に使うのはこのフォルダーの `python.exe` です。自動取得は既定でオフです。既存の配布用Pythonを使う場合はオフのまま配置してください。

ビルド先が `build/windows` の場合、`ctest --test-dir build/windows -R "^cact-(openai-connection|windows-auth.*)$" --output-on-failure` で、署名検証、Windows DPAPIによる保存と復元、Qtの認証画面とローカルのコールバックを確認できます。テストは合成データで動作します。実際のプランで翻訳できるかは、上記の接続テストで確認してください。

### Windows インストーラの生成

Windows CI と同じ UCRT64 のビルド後、`bash tools/stage-windows.sh build/windows build/CACT` で新規フォルダーに本体と受信プログラム、認証用 Python、Qt プラグインと QML、依存 DLL、説明書を配置します。既存の出力先は上書きしません。Inno Setup に `Payload`（このフォルダーの絶対パス）と `Revision`（正式版のタグ名、開発時はコミットの短縮 SHA）を渡して [CACT.iss](packaging/windows/CACT.iss) をコンパイルします。

Windows CI は実際にインストールし、開発環境の PATH を外して合成文の起動テストと認証用ランタイムのテストを実行します。HTML の一致・同梱物・アンインストールを確認後に Actions の成果物を作ります。

Linux は `CACT_BUILD_SCREEN_OCR=ON` でビルドし、`tools/package-linux.sh build/linux` と `tests/linux_package.sh build/CACT-Linux-x86_64.tgz` で配布物を作成・検証します。[公開ワークフロー](.github/workflows/release.yml) は `v0.2.2` タグを対象に、両 OS のテスト成功と main への取り込みを確認してから正式版を公開します。

## フレンドとの個人チャット

「設定」→「フレンドの個人チャットを翻訳」で1対1の専用画面を開きます。ゲーム画面内の小窓から「本文の範囲を選ぶ」で読み取るか、本文だけを貼り付けて翻訳します。小窓を継続監視せず、通常欄のささやきの設定とは独立しています。

ローカル AI はクラウドへ自動で切り替わりません。クラウドの場合は送信先と本文を毎回確認し、「この1件を送って翻訳」を押したときだけ本文を送ります。専用画面を閉じると処理中の翻訳を取り消し、画面の原文と訳文を破棄します。通常オーバーレイ・保存履歴には出ません。

## WindowsとLinuxのオーバーレイ操作

WindowsとLinuxのX11・XWayland環境では、チャットの上に「移動」「履歴」「送信用翻訳」が並びます。「移動」はドラッグして位置を変更します。「履歴」で過去の発言をスクロールし、「通常表示」で新着に戻ります。保存を有効にしている場合は過去のログも参照できます。Windowsでは起動オプション `--chat-log` で公開チャットを保存できます。

| 操作 | 動作 |
| --- | --- |
| ゲームが前面のときに Ctrl+Enter | ゲームに貼り付けるための送信用入力欄を開く |
| ゲームが前面のときに Ctrl+Shift+F8、または「送信用翻訳」 | コピー用の入力欄を開く |
| 日本語の変換を確定して Enter | 訳文をプレビューする |
| 入力欄で Ctrl+Enter | ゲーム用では翻訳して貼り付ける。コピー用では訳文を確認してから Ctrl+Enter でコピーして閉じる |
| F2 → 矢印キー → Enter | オーバーレイの位置を調整して入力に戻る |
| 入力欄で Esc または Ctrl+Shift+F8 | 貼り付けずに閉じる |

ゲームのチャット欄を開いてから貼り付けてください。送信はゲーム画面で内容を確認してから手動で行います。

設定の「背景の不透明度」を左端の **0%（透明）** にすると、チャット全体の背景と各メッセージの背景が消えます。範囲翻訳を使える環境では、翻訳結果の背景も消えます。文字や操作ボタンは残ります。「メッセージごとの背景を表示」の設定は保持され、不透明度を戻すと再び反映されます。

### 自分のチャットの話し方

設定の「送信用の話し方」で現在の送信用 AI を確認し、雰囲気・話し方・追加の指定を選び「保存して適用」を押します。初期値は「ラフなゲーマー」「指定なし」です。受信・履歴・範囲翻訳には適用しません。話し方を保存すると、前の設定で作ったプレビューや処理中の依頼は破棄されます。

保存時に設定フォルダーの `outgoing-styles/` にサービス別の Markdown を作成します。画面下部に保存先を表示します。同じサービス内では複数のモデルやアカウントが同じ設定を使います。保存先は `chatgpt.md`、`openai-api.md`、`gemini.md`、`ollama.md`、`llama-cpp.md`、`strata.md` です。Linux の通常の Ollama とローカル専用の Ollama は同じ設定を使います。Linux の `--no-ollama` 起動時には、連携済みのクラウドを送信用に利用できます。ローカル専用を選ぶとその設定が優先されます。

ファイルを直接編集する場合は UTF-8 で保存し、「ファイルを再読込」を押します。次は `gemini.md` の例です。

~~~markdown
---
tone: gamer
voice: personal
---

英語では they/them を使う。ゲームの略語はそのまま。絵文字は使わない。
~~~

`tone` は `gamer`・`natural`・`polite`・`cheerful`・`bro`、`voice` は `auto`・`masculine`・`feminine`・`neutral`・`personal` です。本文には追加の話し方を240文字以内で記入します。指定内容は平文で保存され、送信用翻訳を依頼するたびに対象 AI に伝わります。秘密や会話履歴は書かないでください。個人の属性名を自動で AI に渡すことはありません。

## 受信チャットの翻訳

募集文や会話は、選択したAIがゲーム用語の辞書を参考にして訳します。人数や周回数の照合に失敗しても訳は表示されます。大事な数字は設定の「原文を表示」で見比べてください。AIに接続できないときも、`gg` や `ww` など[辞書に登録された短文](DICTIONARY.md#英語のチャットスラング)はその場で表示できます。

## ゲーム中にローカルLLMで翻訳する

ゲーム用のGPUを空けたい場合は、[llama.cpp](https://github.com/ggml-org/llama.cpp/blob/master/docs/install.md) と翻訳用の [Hy-MT3 1.8B Q4_K_M](https://huggingface.co/tencent/Hy-MT3-1.8B-GGUF/tree/main) から試す構成です。サーバーとモデルは別途必要です。StrataやOllamaがすでに動いているなら、そのまま手順2へ進めます。

1. llama.cppをインストールし、ビルド先の `CACT-Local-LLM.cmd`（Windows）または `CACT-Local-LLM.sh`（Linux）を一般ユーザーで起動します。初回は約1.35 GBのモデルを取得します。サーバーの終了は Ctrl+C です。
2. CACTの「設定」→「翻訳サービス連携」→「ローカルLLM」で、同じPCで動かしているエンジン、モデル名、ポートを選びます。
3. 「ローカル専用に切替」を押し、「接続テスト」で合成文の訳と応答時間を確認します。設定は次回も有効です。

| エンジン | モデル名の初期値 | ポートの初期値 | 負荷の調整 |
| --- | --- | ---: | --- |
| llama.cpp | `hy-mt3` | 18080 | 付属の起動スクリプトでCPU 2スレッド、同時推論1件、低優先度 |
| [Strata](https://github.com/Niko1221/Strata/blob/main/docs/DETAILS.md) | `strata` | 8080 | 配信画面のポートとモデル名に合わせます。負荷はStrata側で調整します |
| [Ollama](https://docs.ollama.com/) | `qwen2.5:1.5b` | 11434 | 導入済みのローカルモデルにCPU 2スレッド、GPU 0層を要求します |

ローカル専用では、オーバーレイで選んだ新着（PT・ギルド・ささやきを含む）、依頼した送信用の下書き、対応環境での範囲翻訳に同じローカルサーバーを使います。クラウドへのフォールバックは行いません。

CACTの送信先は `127.0.0.1` に限定します。ローカルサーバー側でも外部転送を無効にしてください。翻訳に失敗した受信文は原文を残します。「通常モードに戻す」と従来のクラウド設定も再び有効になります。

## Gemini APIキーで翻訳する

Linux・Windows共通の手順です。Ollamaの起動やChatGPTへのログインは不要です。GoogleのAPI利用料が発生する場合があります。

1. CACTの「設定」から「翻訳サービス連携」→「Gemini API」を開きます。
2. [Google AI Studio](https://aistudio.google.com/apikey) で発行したキーを入力します。今回だけ使う場合は保存のチェックを外したままにします。
3. 「Geminiを使用」（保存する場合は「保存して追加」）を押します。「翻訳モデル」を選び、「接続テスト」で合成文の日本語訳を確認します。「利用状況」から Google AI Studio を開けます。

Geminiを選ぶと、いずれかの画面で選択中の新着で短文辞書にない本文と、翻訳を依頼した下書きをGoogleに送ります。Windowsでは範囲翻訳にも使えます。送信者欄や過去ログは自動送信しません。翻訳失敗時も別のクラウドには転送しません。

「OSの保護機能で保存し、次回も使う」を選ぶと、LinuxではSecret Service（`secret-tool`）、WindowsではDPAPIでキーを保護します。複数のキーを保存し、一覧から切り替えられます。モデルは保存キーごとに記憶します。「連携解除・キー削除」または「保存キーを削除」で選択中の保存キーだけをこのプロファイルから削除できます。Google側でキーを無効にする場合はGoogle AI Studioで操作してください。

Linuxでは「受信チャットはOllamaを優先し、失敗時にGeminiで翻訳」も選べます。配布版は `./CACT --ollama-model qwen2.5:3b` のように手元のモデル名を指定して起動します。指定しない場合やOllama停止時はGeminiを直接使います。送信用の下書きはこの設定にかかわらずGeminiを使います。クラウドに送らない場合は「ローカル専用に切替」を選んでください。

## 継続的インテグレーション

[Linux CI](.github/workflows/linux.yml) と [Windows CI](.github/workflows/windows.yml) は `main`、`dev/**`、`fix/**` へのpush、プルリクエスト、手動実行に対応します。LinuxはXvfb上のX11、WindowsはQtのオフスクリーン環境で操作バーとキー操作を検証します。両OSで配色の変更・キャンセルと、等倍・2倍表示での背景の透明度を検証します。WindowsのCIでは、テスト用の窓にオーバーレイを重ね、背景を透明にしたとき背面の色の変化が画面に反映されることも確認します。認証と受信のテストは合成データで行います。実ゲームへの接続、実アカウントでの認証は行いません。

両OSで `ctest --test-dir <ビルド先> -R '^cact-chatgpt-translation$' --verbose` を実行すると、翻訳と認証復旧を個別に確認できます。起動時と自動再接続中はフィルタで選択した新着チャットを最大8件まで待機させます。認証に失敗した場合は原文を残し、後の手動ログインで過去の発言を送ることはありません。テスト用のローカルサーバーを使い、送信用翻訳、同文の別受信、フィルタ対象外の通信の除外、保存後の履歴も検証します。

`ctest --test-dir <ビルド先> -R '^cact-gemini-translation$' --verbose` では、模擬サーバーと合成文を使ってGeminiの受信・送信用翻訳、キーの切り替えと復元、オーバーレイのフィルタによる送信制御、認証拒否、利用上限を確認できます。実際のAPIキーは不要です。

キー保存のCIでは、Linuxは一時ホームと専用のD-BusセッションでGNOME Keyringを起動し、Windowsは一時プロファイルでDPAPIを使います。どちらも合成キーを保存・復元・削除して、別の連携先の情報が残ることを確認します。

## 合成PoC

合成fixtureからTCP再構築とフレームデコードを行い、共有履歴をQtオーバーレイに表示する。実ゲームのパケット翻訳は公開チャットを識別できることを検証してから有効にする。

合成チャットは通常起動で試験用の固定訳を使う。起動時にローカルOllamaのモデル名を指定すると、同じ共有履歴で英語・韓国語のメッセージを日本語に翻訳できる。受信イベントごとに一度だけ依頼し、応答待ちと失敗を共有履歴に表示する。モデルの比較と採用判断は [CACT-07](https://github.com/kwhbw54/codex-anima-translator/issues/9) で管理する。

- [ビルド・起動手順とBatch 001の検証記録](POC.md)
- [透過オーバーレイの操作と暫定OCRの起動手順](GUI.md)
- [ローカルOllamaの起動手順とBatch 003の検証記録](TRANSLATION.md)
- [SQLite用語辞書の契約・導入と翻訳品質の評価](DICTIONARY.md)
- [受信アダプター、合成検証、実ゲーム接続の確認状況](RECEIVE.md)
- [設計と観測根拠](DESIGN.md)
- [追加設計決議001](DECISION-001.md)
- [開発運用決議002](DECISION-002.md)
- [ロードマップ・依存関係・受入条件](ROADMAP.md)
- [CACT開発規約](AGENTS.md)
- [開発Issues](https://github.com/kwhbw54/codex-anima-translator/issues)
- [GitHub Project](https://github.com/users/kwhbw54/projects/1)

設計判断とレビューはChatGPT Chat、開発環境と進捗管理はWork、実装と検証はCodexが担当する。
