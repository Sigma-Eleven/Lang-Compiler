# Lang Compiler 课程设计材料

本目录区分正式课程设计报告草稿、改造技术材料、原项目审查基线和实测记录。

## 材料索引

- [report.md](report.md)：正式课程设计报告草稿；技术章节已建立，个人信息和本人实际贡献待填写
- [materials.md](materials.md)：改造技术材料与 AI 辅助过程汇编
- [project_audit.md](project_audit.md)：改名前原 LuduScript 项目的只读审查与基线记录
- [test_record.md](test_record.md)：Lang Compiler 改名后的最终实测记录
- [screenshots/README.md](screenshots/README.md)：5 张实际运行结果图片及生成说明

`project_audit.md`、参考来源段落和改造前后对比中出现的 LuduScript 是明确标注的历史来源信息；当前项目、命令、路径、构建目标和展示材料使用 Lang Compiler / Lang。

## 待提交前由本人填写

以下信息必须由项目作者本人提供，当前文档不代为猜测：

| 项目 | 内容 |
| --- | --- |
| 成员姓名 | 待填写 |
| 学号 | 待填写 |
| 班级 | 待填写 |
| 个人贡献说明 | 待本人根据实际复核、修改和答辩准备情况填写 |
| 提交日期 | 待填写 |

人工复核时，建议至少完成：

1. 按 `README.md` 从全新目录构建一次。
2. 运行 CTest 并观察 5/5 通过。
3. 使用 Python 3.13+ 运行完整测试；当前脚本共 134 个用例，其中 Lexer 5、Parser 23、IR/循环 53、CLI 11、Interpreter/示例 42。134 是当前脚本统计，历史执行记录见 `test_record.md`，不代表本次阅读文档时刚完成运行。
4. 分别运行默认、`--tokens`、`--ast`、`--emit-ir` 模式。
5. 对照 `report.md` 的 AI 与人工贡献记录，补写本人实际检查、修改或调试的步骤。
6. 如果对代码做了额外人工修改，更新正式报告和 Git 差异说明。
