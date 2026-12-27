import {readFile} from 'node:fs/promises';
import path from 'node:path';
import cpp from '@ast-grep/lang-cpp';
import {parse, registerDynamicLanguage} from '@ast-grep/napi';

registerDynamicLanguage({cpp});

export const children = (node) => node.children().filter((n) => n.isNamed() && n.kind() !== 'comment');
export const all = (node, kind) => node.findAll({rule: {kind}});

export async function sourceTree(root, file) {
  const source = await readFile(path.join(root, file), 'utf8');
  return moduleTree(source);
}

// The grammar treats "export namespace" as a function and "import :x" as a label.
// Mask only module control tokens, leaving declaration offsets and source lines intact.
export function moduleTree(source) {
  const exports = new Set(),
    imports = [];
  let module;
  const input = source.replace(
    /^([ \t]*)(?:(export)[ \t]+)?(module|import)\b[ \t]*([^;\n]*);|^[ \t]*export\b/gm,
    (text, indent, visible, directive, value, position) => {
      if (!directive) exports.add(source.slice(0, position).split('\n').length - 1);
      else if (directive === 'module' && visible) module = value.trim();
      else if (directive === 'import' && visible) imports.push(value.trim());
      return ' '.repeat(text.length);
    },
  );
  let tree = parse('cpp', input).root();
  // In a return expression the C++ grammar can misread a functional cast
  // as a declaration and swallow the rest of the namespace. Retry just
  // the affected complete return lines, preserving byte and line positions.
  const recovery = new Set();
  for (const error of all(tree, 'ERROR')) {
    const {start, end} = error.range();
    if (start.line === end.line) continue;
    const statement = error.ancestors().find((node) => node.kind() === 'return_statement');
    if (statement) recovery.add(statement.range().start.line);
  }
  if (recovery.size) {
    const lines = input.split('\n');
    for (const line of recovery) {
      if (/^\s*return\s+[^;{}]+;\s*$/.test(lines[line])) lines[line] = ' '.repeat(lines[line].length);
    }
    tree = parse('cpp', lines.join('\n')).root();
  }
  return {source, module, imports, exports, tree};
}
