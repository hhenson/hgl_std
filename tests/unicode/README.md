The three compressed files are exact copies of the [Unicode 18.0.0 Character
Database](https://www.unicode.org/Public/18.0.0/ucd/) inputs named in
[the lowercase table](../../native/hgraph/std/lower_table.hpp). They are
covered by [Unicode's data license](LICENSE). The gate verifies their hashes
before testing every mapping and property used by STDTEXT-19.

From the repository root, build and run the test with a C++20 compiler.

```sh
g++ -std=c++20 -I native/hgraph tests/unicode/lower_table.cpp -o lower-table-test
scripts/check-lower-table ./lower-table-test
```
