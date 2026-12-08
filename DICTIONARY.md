# SQLite用語辞書と翻訳品質評価

Batch 004では、日英韓のSQLite辞書を一度読み込み、ローカルOllamaへ送る合成チャットで一致した用語を補助情報に使う。評価セットは数量、役割、地名、固有名詞を扱う。[#10 SQLite用語辞書](https://github.com/kwhbw54/codex-anima-translator/issues/10) · [#9 ローカル受信翻訳](https://github.com/kwhbw54/codex-anima-translator/issues/9)

## ファイル契約

用語ファイルはCACT向けに書き出した単体のSQLiteデータベースとする。`PRAGMA user_version` は `1`。テーブル `cact_terms` は `id INTEGER PRIMARY KEY` と、`en`、`ko`、`ja` の `TEXT` 列を持つ。元データベースとは別ファイルにし、書き出しを終えて接続を閉じてから指定する。作成例に含む固有名詞と会話は合成データ。[合成辞書のSQL](fixtures/term_dictionary.sql)

- 接続は読み取り専用かつ `immutable` とし、読み込み後に閉じる。WALまたはロールバックジャーナルが残るファイルは受け付けない。ファイルは16 MiB・8,192行まで。用語ごとに1行の文字列で96 UTF-16単位まで受け付ける。[QtのSQLite接続オプション](https://doc.qt.io/qt-6/sql-driver.html#qsqlite-for-sqlite-version-3-and-above) · [SQLiteのURIパラメーター](https://www.sqlite.org/uri.html#coreqp)
- `NULL`、空欄、不正な用語はその方向の候補から除く。検索ではUnicode NFKCと大小文字の折り畳みを適用する。同じ正規化済み表記に複数の訳語が対応する場合は、その翻訳方向の結果を空にする。
- `TermDictionary::lookup` は完全一致の名称検索。メール添付で使う際は、空の結果を元の名称に戻し、数量と金額はそのまま利用できる。メール画面と受信処理の統合は後続工程。[#24 メール翻訳ビューアー](https://github.com/kwhbw54/codex-anima-translator/issues/24)
- 合成チャットでは英文の単語境界と、韓国語の代表的な後置助詞を扱う。重なる候補は長い語を優先し、1メッセージの補助情報は重複を除いて8件まで。原文を保持し、一致した用語だけを同じ翻訳リクエストに加える。辞書の指定がない場合や読み込めない場合も翻訳を続ける。

## 起動と評価

UbuntuのSQLiteドライバーは `libqt6sql6-sqlite`。Ollamaはローカル専用モードで起動する。[Ollamaの準備とビルド手順](TRANSLATION.md#起動)

~~~sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure

cact_fixture_dir=$(mktemp -d)
python3 - "$cact_fixture_dir/terms.sqlite" <<'PY'
from pathlib import Path
import sqlite3
import sys

with sqlite3.connect(sys.argv[1]) as database:
    database.executescript(Path('fixtures/term_dictionary.sql').read_text(encoding='utf-8'))
PY

./build/cact-overlay --ollama-model qwen2.5:1.5b --dictionary "$cact_fixture_dir/terms.sqlite"

# 用語辞書なし・ありの順で評価する
./build/cact-translation-quality --ollama-model qwen2.5:1.5b
./build/cact-translation-quality --ollama-model qwen2.5:1.5b --dictionary "$cact_fixture_dir/terms.sqlite"
~~~

評価器は組み込みの合成8ケースを使い、訳文と未達項目を出力する。必須語や個数表現を確認し、参照訳が条件を満たすことと、既知の誤訳が検出されることは、モデルなしでCTestに含める。実モデル評価は、完了した翻訳が条件を満たさない場合は終了コード `1`、翻訳要求や設定の失敗は `2`。文全体の意味、否定、自然さは目視評価の対象。[合成評価ケース](fixtures/translation_quality.json)

## 確認結果

Ubuntu 26.04.1、Qt 6.10.2でDebug・Release・ASan/UBSanのCTestが各7/7合格。完全一致、欠損・競合、ファイルが存在しない場合、辞書の上限、韓国語の助詞、ローカル翻訳リクエストの原文と補助情報を検証した。Wayland・XWaylandのQtテストは各13件合格。実Ollamaを使ったオーバーレイ起動では、有効な辞書と存在しない辞書の両方で合成2件が翻訳された。読み取り専用ファイルの比較と実Ollama評価のSHA-256照合で、辞書ファイルの内容が一致することを確認した。

前バッチと同じOllama 0.40.15を使い、Ryzen AI Max+ 395のCPUのみ、コンテナ6 CPU・8 GiB、クラウド機能無効の状態で測定した。各条件で `qwen2.5:1.5b` をロードしてから同じ8件を翻訳した。

| 条件 | EN→JA | KO→JA | 全必須項目を満たしたケース |
| --- | ---: | ---: | ---: |
| 辞書なし | 0/4 | 0/4 | 0/8 |
| 辞書あり | 4/4 | 2/4 | 6/8 |

辞書ありでは回復薬、ヒーラー、合成固有名詞が改善した。韓国語の残り2件では、個数の韓国語表記が残る場合と、3個を3種に置き換える誤訳があった。実ゲーム通信、図鑑からの実データ書き出し、長文、多数モデルの品質は未検証。正式採用モデルは保留。
