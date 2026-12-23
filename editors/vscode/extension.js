// Minimal VS Code client wiring `aegir lsp --stdio` (tree-sitter grammar lives
// in grammar/tree-sitter and TextMate fallback in syntaxes/).
const { workspace } = require("vscode");
const { LanguageClient, TransportKind } = require("vscode-languageclient/node");

let client;
function activate(context) {
  const config = workspace.getConfiguration("aegir");
  const command = config.get("serverPath", "aegir");
  const serverOptions = {
    command,
    args: ["lsp", "--stdio"],
    transport: TransportKind.stdio,
  };
  client = new LanguageClient("aegir", "Aegir Language Server", serverOptions, {
    documentSelector: [{ scheme: "file", language: "aegir" }],
  });
  context.subscriptions.push(client.start());
}
function deactivate() {
  return client ? client.stop() : undefined;
}
module.exports = { activate, deactivate };
