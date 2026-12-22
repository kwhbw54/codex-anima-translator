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

[Windows CI](.github/workflows/windows.yml) はGitHubのWindows Runnerでアプリと受信プログラムをビルドし、合成データによる受信・OAuthテストとアプリの起動を検証します。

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
