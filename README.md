# Codex Anima Chat Translator (CACT)

Codex Animaのゲーム内コミュニケーションを翻訳するLinux専用アプリ。一般、叫ぶ、全体、パーティー、ギルド、ささやきを優先し、表示対象を設定できる複数オーバーレイと、独立したメールビューアーを開発する。発信用の翻訳は、日本語から英語・韓国語への翻訳結果をプレイヤーが確認し、自分でゲーム内に送信する。

Ubuntuを優先し、C++20、Qt 6 / QML、libpcap、SQLiteを使う。翻訳はローカルで処理し、翻訳バックエンドは交換可能にする。OllamaとLocal AI Fabric（LAF）は任意。モデルは速度と品質を実測して決める。

## 合成PoC

合成fixtureからTCP再構築とフレームデコードを行い、共有履歴をQtオーバーレイに表示する。実通信機能の運用は、ゲーム運営規約の確認と必要なプロトコル検証が完了するまで保留する。

合成チャットは通常起動で試験用の固定訳を使う。起動時にローカルOllamaのモデル名を指定すると、同じ共有履歴で英語・韓国語のメッセージを日本語に翻訳できる。受信イベントごとに一度だけ依頼し、応答待ちと失敗を共有履歴に表示する。モデルの比較と採用判断は [CACT-07](https://github.com/kwhbw54/codex-anima-translator/issues/9) で管理する。

- [ビルド・起動手順とBatch 001の検証記録](POC.md)
- [チャンネル設定・復元・新着追従の操作と検証](GUI.md)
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
