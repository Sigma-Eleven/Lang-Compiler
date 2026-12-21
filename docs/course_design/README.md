# Lang Compiler 课程设计历史归档

本目录保存项目早期课程设计和旧 DSL 阶段的历史材料，不是当前 `cfront` 使用说明。
旧 DSL 的生产实现、测试、示例和当前功能文档已经从项目源码中移除。

## 归档内容

- [report.md](report.md)：课程设计报告历史草稿。
- [materials.md](materials.md)：旧 DSL 与早期改造阶段技术记录。
- [project_audit.md](project_audit.md)：改名前原 LuduScript 项目的只读审查。
- [test_record.md](test_record.md)：早期改名与旧 DSL 阶段测试记录。
- [screenshots/README.md](screenshots/README.md)：历史运行结果图片说明。

这些文档中的 `lang` 命令、旧 DSL 语法、示例、测试数量和构建路径均为当时历史
事实，不再对应仓库当前源码或可执行产品。

当前项目只维护 C 语言子集编译器 `cfront`。最新构建、CLI、功能边界和测试入口以
项目根目录的 `README.md`、`docs/testing.md`、`docs/architecture.md` 和
`docs/cfront/` 冻结契约为准。
