// SPDX-License-Identifier: GPL-3.0-or-later
// The guide (M8): the pages in assets/guide, which are Markdown so that they can be read on the project's page
// too. Only what those pages use is understood: headings, paragraphs, lists, bold, code and links.
import 'dart:async';

import 'package:flutter/gestures.dart';
import 'package:flutter/services.dart' show rootBundle;
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import 'report_screen.dart' show openLink;

/// The pages, in the order of the list.
const guidePages = [
  'start',
  'drawing',
  'constraints',
  'plans',
  'parts',
  'assemblies',
  'sheets',
  'files',
  'problems',
  'privacy',
];

enum MdKind { title, heading, paragraph, bullet, numbered }

/// A block of a page. [number] is that of a [MdKind.numbered] item.
typedef MdBlock = ({MdKind kind, String text, int number});

List<MdBlock> parseGuide(String source) {
  final blocks = <MdBlock>[];
  for (final part in source.replaceAll('\r', '').split(RegExp(r'\n\s*\n'))) {
    for (final line in part.split('\n')) {
      if (line.trim().isEmpty) continue;
      if (line.startsWith('# ')) {
        blocks.add((kind: MdKind.title, text: line.substring(2), number: 0));
      } else if (line.startsWith('## ')) {
        blocks.add((kind: MdKind.heading, text: line.substring(3), number: 0));
      } else if (line.startsWith('- ')) {
        blocks.add((kind: MdKind.bullet, text: line.substring(2), number: 0));
      } else if (RegExp(r'^(\d+)\. (.*)$').firstMatch(line) case final m?) {
        blocks.add((kind: MdKind.numbered, text: m[2]!, number: int.parse(m[1]!)));
      } else {
        blocks.add((kind: MdKind.paragraph, text: line, number: 0));
      }
    }
  }
  return blocks;
}

/// The pieces of a line: plain, bold, code, or a link with its target.
List<({String text, bool bold, bool code, String? link})> parseLine(String line) => [
  for (final m in RegExp(r'\*\*(.+?)\*\*|`(.+?)`|\[(.+?)\]\((.+?)\)|((?:(?!\*\*|`|\[.+?\]\().)+)').allMatches(line))
    (text: m[1] ?? m[2] ?? m[3] ?? m[5]!, bold: m[1] != null, code: m[2] != null, link: m[4]),
];

Future<String> _load(String page) => rootBundle.loadString('assets/guide/$page.md');

/// The list of the pages.
class GuideScreen extends StatefulWidget {
  const GuideScreen({super.key});

  @override
  State<GuideScreen> createState() => _GuideScreenState();
}

class _GuideScreenState extends State<GuideScreen> {
  late final Future<List<String>> _titles = Future.wait([
    for (final page in guidePages) _load(page).then((s) => parseGuide(s).first.text),
  ]);

  @override
  Widget build(BuildContext context) => Scaffold(
    appBar: AppBar(title: Text(AppLocalizations.of(context).guide)),
    body: FutureBuilder(
      future: _titles,
      builder: (context, titles) => ListView(
        children: [
          for (final (i, title) in (titles.data ?? const <String>[]).indexed)
            ListTile(
              key: Key('guide-${guidePages[i]}'),
              title: Text(title),
              trailing: const Icon(Icons.chevron_right),
              onTap: () =>
                  Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => GuidePage(page: guidePages[i]))),
            ),
        ],
      ),
    ),
  );
}

class GuidePage extends StatefulWidget {
  const GuidePage({super.key, required this.page});

  final String page;

  @override
  State<GuidePage> createState() => _GuidePageState();
}

class _GuidePageState extends State<GuidePage> {
  late final Future<List<MdBlock>> _blocks = _load(widget.page).then(parseGuide);
  final _taps = <String, TapGestureRecognizer>{};

  @override
  void dispose() {
    for (final t in _taps.values) {
      t.dispose();
    }
    super.dispose();
  }

  void _follow(String link) {
    if (link.endsWith('.md') && !link.contains('/')) {
      final page = link.substring(0, link.length - 3);
      Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => GuidePage(page: page)));
    } else {
      unawaited(openLink(context, link));
    }
  }

  TextSpan _spans(String line, TextStyle? style) {
    final colours = Theme.of(context).colorScheme;
    return TextSpan(
      style: style,
      children: [
        for (final p in parseLine(line))
          TextSpan(
            text: p.text,
            style: TextStyle(
              fontWeight: p.bold ? FontWeight.w600 : null,
              fontFamily: p.code ? 'monospace' : null,
              color: p.link == null ? null : colours.primary,
              decoration: p.link == null ? null : TextDecoration.underline,
            ),
            recognizer: p.link == null ? null : _taps.putIfAbsent(p.link!, () => TapGestureRecognizer()..onTap = () => _follow(p.link!)),
          ),
      ],
    );
  }

  Widget _block(MdBlock b) {
    final text = Theme.of(context).textTheme;
    final body = text.bodyLarge?.copyWith(height: 1.45);
    return switch (b.kind) {
      MdKind.title => const SizedBox.shrink(), // it is in the bar
      MdKind.heading => Padding(
        padding: const EdgeInsets.only(top: 24, bottom: 8),
        child: Semantics(header: true, child: Text.rich(_spans(b.text, text.titleLarge))),
      ),
      MdKind.paragraph => Padding(
        padding: const EdgeInsets.symmetric(vertical: 6),
        child: Text.rich(_spans(b.text, body)),
      ),
      MdKind.bullet || MdKind.numbered => Padding(
        padding: const EdgeInsets.symmetric(vertical: 4),
        child: Row(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            ConstrainedBox(
              constraints: const BoxConstraints(minWidth: 28),
              child: Text(b.kind == MdKind.bullet ? '•' : '${b.number}.', style: body),
            ),
            Expanded(child: Text.rich(_spans(b.text, body))),
          ],
        ),
      ),
    };
  }

  @override
  Widget build(BuildContext context) => FutureBuilder(
    future: _blocks,
    builder: (context, blocks) => Scaffold(
      appBar: AppBar(title: Text(blocks.data?.first.text ?? '')),
      body: SelectionArea(
        child: SingleChildScrollView(
          key: Key('guide-text-${widget.page}'),
          padding: const EdgeInsets.fromLTRB(16, 0, 16, 32),
          child: Align(
            alignment: Alignment.topCenter,
            child: ConstrainedBox(
              constraints: const BoxConstraints(maxWidth: 680),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [for (final b in blocks.data ?? const <MdBlock>[]) _block(b)],
              ),
            ),
          ),
        ),
      ),
    ),
  );
}
