# Codex Anima Chat Translator (CACT)

Codex Animaのゲーム内コミュニケーションを翻訳するLinux専用アプリ。一般、叫ぶ、全体、パーティー、ギルド、ささやきを優先し、表示対象を設定できる複数オーバーレイと、独立したメールビューアーを開発する。発信用の翻訳は、日本語から英語・韓国語への翻訳結果をプレイヤーが確認し、自分でゲーム内に送信する。

Ubuntuを優先し、C++20、Qt 6 / QML、libpcap、SQLiteを使う。翻訳はローカルで処理し、翻訳バックエンドは交換可能にする。OllamaとLocal AI Fabric（LAF）は任意。モデルは速度と品質を実測して決める。

## 開発の開始点

初期PoCは、合成fixtureを入力とするデコーダーとQtオーバーレイを対象とする。実通信機能の運用は、ゲーム運営規約の確認と必要なプロトコル検証が完了するまで保留する。

- [初期PoCのビルド・起動手順と検証記録](POC.md)
- [設計と観測根拠](DESIGN.md)
- [追加設計決議001](DECISION-001.md)
- [ロードマップ・依存関係・受入条件](ROADMAP.md)
- [エージェントとPRの運用](AGENTS.md)
- [開発Issues](https://github.com/kwhbw54/codex-anima-translator/issues)
- [GitHub Project](https://github.com/users/kwhbw54/projects/1)

設計判断とレビューはChatGPT Chat、開発環境と進捗管理はWork、実装と検証はCodexが担当する。
