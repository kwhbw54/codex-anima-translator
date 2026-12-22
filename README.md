# Codex Anima Chat Translator (CACT)

Codex Animaのゲーム内コミュニケーションを翻訳するアプリ。一般、叫ぶ、全体、パーティー、ギルド、ささやきを優先し、表示対象を設定できる複数オーバーレイと、独立したメールビューアーを開発する。発信用の翻訳は、日本語から英語・韓国語への翻訳結果をプレイヤーが確認し、自分でゲーム内に送信する。

Linux版はUbuntuを優先し、C++20、Qt 6 / QML、libpcap、SQLiteを使う。翻訳バックエンドは交換可能で、OllamaとLocal AI Fabric（LAF）は任意。モデルは速度と品質を実測して決める。

## Windows版の試用

Windows版はWindows 11 x64向けに試用中です。翻訳はChatGPT連携を使い、ローカルLLMは無効です。ゲーム内チャットの受信には、利用者がインストールした[Npcap](https://npcap.com/)を使います。

試用ZIPの `CACT-ChatGPT-Test.cmd` を開くと、テスト専用のプロファイルでChatGPT連携を確認できます。「ChatGPTで続ける」で対象のアカウントとワークスペースを選び、CACTに戻って「接続テスト」を押します。

認証コードの交換で `invalid_grant` が返ると、CACTは同じ登録を使って新しい認証リンクを一度だけ作ります。CACTに戻り、「既定のブラウザーで開く」または「リンクをコピー」で新しいリンクを開き、同じアカウントでログインしてください。以前のリンクは再利用できません。

ブラウザーに `3p_login_workspace_scope_denied` が出たら、登録に対応するアカウントとワークスペースを確認します。異なるアカウントを使う場合はCACTで認証をキャンセルし、登録済みの連携先を選ぶか「別のアカウントで連携」を押してください。認証とモデル取得が成功すると連携先が切り替わります。PT・ギルド・ささやきの送信許可は登録ごとに設定でき、新しい登録ではオフです。通常起動と接続テストは設定と認証情報を共有しません。

認証で止まった場合は、CACTの版、ChatGPTのプラン、表示されたエラーコードとリクエストIDをお知らせください。テスト専用の診断ログは `%LOCALAPPDATA%\CACT-Windows-Prototype\chatgpt-test\cact.log` にあります。

サポートには必要なエラー行だけを共有してください。認証リンク、認証コード、トークン、アカウント情報は共有しないでください。ブラウザーだけに表示され、CACTに返らなかったエラーはログに記録できません。

### Windows x64で認証機能をビルドする

Windows CIと同じ構成でビルドするには、CMakeに `-DCACT_BUILD_CHATGPT_PROTOTYPE=ON -DCACT_BUNDLE_WINDOWS_AUTH=ON` を指定します。初回ビルドで組み込み版Python、PyJWT、cryptographyと依存パッケージを取得し、[固定したSHA-256](cmake/windows_auth.cmake)を照合して実行ファイル横の `python` に展開します。認証に使うのはこのフォルダーの `python.exe` です。自動取得は既定でオフです。既存の配布用Pythonを使う場合はオフのまま配置してください。

ビルド先が `build/windows` の場合、`ctest --test-dir build/windows -R "^cact-(openai-connection|windows-auth.*)$" --output-on-failure` で、署名検証、Windows DPAPIによる保存と復元、Qtの認証画面とローカルのコールバックを確認できます。テストは合成データで動作します。実際のプランで翻訳できるかは、上記の接続テストで確認してください。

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

## 継続的インテグレーション

[Linux CI](.github/workflows/linux.yml) と [Windows CI](.github/workflows/windows.yml) は `main`、`dev/**`、`fix/**` へのpush、プルリクエスト、手動実行に対応します。LinuxはXvfb上のX11、WindowsはQtのオフスクリーン環境で操作バーとキー操作を検証します。両OSで配色の変更・キャンセルと、等倍・2倍表示での背景の透明度を検証します。WindowsのCIでは、テスト用の窓にオーバーレイを重ね、背景を透明にしたとき背面の色の変化が画面に反映されることも確認します。認証と受信のテストは合成データで行います。実ゲームへの接続、アカウントの認証、配布ファイルの公開は行いません。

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
