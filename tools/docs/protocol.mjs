import fs from 'node:fs/promises';
import path from 'node:path';
import protobuf from 'protobufjs';

const directory = 'src/protocol';

const cell = (value) =>
  String(value ?? '')
    .replaceAll('|', '\\|')
    .replaceAll('\n', '<br>');
const anchor = (name) => name.replace(/^\./, '').toLowerCase().replaceAll('.', '');

export async function protocolPages(root, link) {
  const model = new protobuf.Root();
  const owners = new Map();
  const schemas = new Set([directory + '/service.proto']);
  for (const source of schemas) {
    const before = new Set(types(model));
    const parsed = protobuf.parse(await fs.readFile(path.join(root, source), 'utf8'), model, {
      keepCase: true,
      alternateCommentMode: true,
    });
    for (const name of parsed.imports ?? []) {
      if (!/^[\w/-]+\.proto$/.test(name) || path.isAbsolute(name)) throw Error('Unsupported import: ' + name);
      schemas.add(directory + '/' + name);
    }
    for (const item of types(model)) if (!before.has(item)) owners.set(item, source);
  }
  model.resolveAll();
  const route = (source) => 'reference/protocol/' + path.posix.relative(directory, source).slice(0, -6);
  const reference = (type) =>
    type && owners.has(type)
      ? `[${type.fullName.slice(1)}](${link(route(owners.get(type)) + '/#' + anchor(type.fullName))})`
      : undefined;
  return [...schemas].sort().map((source) => {
    const items = [...owners].filter(([, owner]) => owner === source).map(([item]) => item);
    const symbols = [];
    const blocks = items.map((item) => {
      const name = item.fullName.slice(1),
        id = anchor(item.fullName);
      symbols.push([name, id, item.name]);
      const member = (key) => {
        const target = id + '-' + key;
        symbols.push([name + '.' + key, target, item.name + '.' + key]);
        return `<span id="${target}"><code>${key}</code></span>`;
      };
      const title = `## ${name}\n\n${item.comment ?? ''}\n`;
      if (item instanceof protobuf.Enum) {
        return (
          title +
          '\n| Value | Number | Description |\n| --- | --- | --- |\n' +
          Object.entries(item.values)
            .map(([name, number]) => `| ${member(name)} | ${number} | ${cell(item.comments?.[name])} |`)
            .join('\n')
        );
      }
      const fields = item.fieldsArray.map((field) => {
        const presence = field.map
          ? `map<${field.keyType}>`
          : field.repeated
            ? 'repeated'
            : field.options?.proto3_optional
              ? 'optional'
              : field.partOf
                ? `oneof ${field.partOf.name}`
                : 'singular';
        return `| ${member(field.name)} | ${field.id} | ${reference(field.resolvedType) ?? `\`${field.type}\``} | ${cell(presence)} | ${cell(field.comment)} |`;
      });
      return (
        title +
        '\n| Field | Tag | Type | Presence | Description |\n| --- | --- | --- | --- | --- |\n' +
        fields.join('\n')
      );
    });
    return {
      route: route(source),
      title: path.posix.relative(directory, source),
      source,
      symbols,
      body: `Generated from the owning schema. [Source](SOURCE_URL). Generated language bindings are not a second schema authority.\n\n${blocks.join('\n\n')}`,
    };
  });
}

function types(namespace) {
  return Object.values(namespace.nested ?? {}).flatMap((item) => [
    ...(item instanceof protobuf.Type || item instanceof protobuf.Enum ? [item] : []),
    ...types(item),
  ]);
}
