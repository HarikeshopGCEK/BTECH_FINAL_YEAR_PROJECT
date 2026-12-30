import 'package:flutter/material.dart';
import 'package:google_fonts/google_fonts.dart';
import 'package:intl/intl.dart';
import 'package:provider/provider.dart';
import '../models/bms_models.dart';
import '../providers/bms_provider.dart';
import '../theme/app_theme.dart';
import '../widgets/common_widgets.dart';

class HistoryScreen extends StatefulWidget {
  const HistoryScreen({super.key});

  @override
  State<HistoryScreen> createState() => _HistoryScreenState();
}

class _HistoryScreenState extends State<HistoryScreen> {
  int _selectedType = 0;
  final types = ['All', 'Charging', 'Discharging'];

  @override
  Widget build(BuildContext context) {
    final isDark = Theme.of(context).brightness == Brightness.dark;
    final textColor = isDark ? Colors.white : AppTheme.textPrimaryLight;
    final bms = context.watch<BmsProvider>();
    final allCycles = bms.cycles;
    final filtered = _selectedType == 0
        ? allCycles
        : allCycles
            .where((c) => c.type.toLowerCase() == types[_selectedType].toLowerCase())
            .toList();

    final avgTemp = allCycles.isEmpty
        ? bms.device.avgTempC
        : allCycles.map((c) => c.meanTempC).reduce((a, b) => a + b) /
            allCycles.length;
    final totalKwh =
        allCycles.fold<double>(0, (sum, c) => sum + c.energyWh) / 1000.0;

    final grouped = <String, List<BmsCycle>>{};
    final dateFmt = DateFormat('EEE, MMM d');
    for (final c in filtered) {
      final key = dateFmt.format(c.endedAt);
      grouped.putIfAbsent(key, () => []).add(c);
    }

    return Scaffold(
      appBar: AppBar(
        title: const Text('Battery History'),
        leading: IconButton(
          icon: Icon(Icons.arrow_back_ios_new_rounded, color: textColor),
          onPressed: () => Navigator.pop(context),
        ),
        actions: [
          PopupMenuButton<String>(
            icon: Icon(Icons.download_outlined, color: textColor),
            itemBuilder: (_) => [
              const PopupMenuItem(
                  value: 'csv',
                  child: Row(children: [
                    Icon(Icons.table_chart_outlined, size: 18),
                    SizedBox(width: 8),
                    Text('Export CSV')
                  ])),
              const PopupMenuItem(
                  value: 'pdf',
                  child: Row(children: [
                    Icon(Icons.picture_as_pdf_outlined, size: 18),
                    SizedBox(width: 8),
                    Text('Export PDF')
                  ])),
            ],
          ),
        ],
      ),
      body: Column(
        children: [
          // Summary Row
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 20),
            child: Row(
              children: [
                Expanded(
                    child: _SummaryMini(
                        'Avg Temp',
                        '${avgTemp.toStringAsFixed(1)}°C',
                        Icons.thermostat_rounded,
                        AppTheme.criticalRed)),
                const SizedBox(width: 10),
                Expanded(
                    child: _SummaryMini(
                        'Energy',
                        '${totalKwh.toStringAsFixed(2)} kWh',
                        Icons.bolt,
                        AppTheme.primaryGreen)),
                const SizedBox(width: 10),
                Expanded(
                    child: _SummaryMini(
                        'Sessions',
                        '${allCycles.length}',
                        Icons.loop_rounded,
                        AppTheme.electricBlue)),
              ],
            ),
          ),
          const SizedBox(height: 16),

          // Filter
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 20),
            child: Row(
              children: types.asMap().entries.map((e) {
                final selected = _selectedType == e.key;
                return Expanded(
                  child: GestureDetector(
                    onTap: () => setState(() => _selectedType = e.key),
                    child: AnimatedContainer(
                      duration: const Duration(milliseconds: 200),
                      margin: const EdgeInsets.symmetric(horizontal: 3),
                      padding: const EdgeInsets.symmetric(vertical: 10),
                      decoration: BoxDecoration(
                        color: selected
                            ? AppTheme.primaryGreen
                            : Colors.transparent,
                        borderRadius: BorderRadius.circular(12),
                        border: Border.all(
                          color: selected
                              ? AppTheme.primaryGreen
                              : Colors.grey.withOpacity(0.3),
                        ),
                      ),
                      child: Text(e.value,
                          textAlign: TextAlign.center,
                          style: GoogleFonts.inter(
                              fontSize: 13,
                              fontWeight: FontWeight.w600,
                              color: selected ? Colors.white : Colors.grey)),
                    ),
                  ),
                );
              }).toList(),
            ),
          ),
          const SizedBox(height: 16),

          // Timeline List
          Expanded(
            child: filtered.isEmpty
                ? Center(
                    child: Text('No cycles logged yet',
                        style: GoogleFonts.inter(color: Colors.grey)),
                  )
                : ListView(
                    padding: const EdgeInsets.symmetric(horizontal: 20),
                    children: [
                      ...grouped.entries.map((entry) => _TimelineDay(
                            date: entry.key,
                            sessions: entry.value.map((c) {
                              final timeFmt = DateFormat('hh:mm a');
                              return _SessionData(
                                type: c.type,
                                start: timeFmt.format(c.startedAt),
                                end: timeFmt.format(c.endedAt),
                                energy: '${c.energyWh.toStringAsFixed(1)} Wh',
                                tempAvg: '${c.meanTempC.toStringAsFixed(1)}°C',
                                startSoc: c.startSoc.round(),
                                endSoc: c.endSoc.round(),
                              );
                            }).toList(),
                          )),
                      const SizedBox(height: 20),
                    ],
                  ),
          ),
        ],
      ),
    );
  }
}

class _SummaryMini extends StatelessWidget {
  final String label;
  final String value;
  final IconData icon;
  final Color color;

  const _SummaryMini(this.label, this.value, this.icon, this.color);

  @override
  Widget build(BuildContext context) {
    final isDark = Theme.of(context).brightness == Brightness.dark;
    return Container(
      padding: const EdgeInsets.all(12),
      decoration: BoxDecoration(
        color: isDark ? AppTheme.cardDark : AppTheme.cardLight,
        borderRadius: BorderRadius.circular(14),
        boxShadow: [
          BoxShadow(
            color: Colors.black.withOpacity(0.05),
            blurRadius: 8,
          )
        ],
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Icon(icon, color: color, size: 18),
          const SizedBox(height: 6),
          Text(value,
              style: GoogleFonts.inter(
                  fontSize: 14,
                  fontWeight: FontWeight.w800,
                  color: isDark ? Colors.white : AppTheme.textPrimaryLight)),
          Text(label,
              style: GoogleFonts.inter(
                  fontSize: 11,
                  color: isDark
                      ? AppTheme.textSecondaryDark
                      : AppTheme.textSecondaryLight)),
        ],
      ),
    );
  }
}

class _SessionData {
  final String type;
  final String start;
  final String end;
  final String energy;
  final String tempAvg;
  final int startSoc;
  final int endSoc;

  _SessionData({
    required this.type,
    required this.start,
    required this.end,
    required this.energy,
    required this.tempAvg,
    required this.startSoc,
    required this.endSoc,
  });
}

class _TimelineDay extends StatelessWidget {
  final String date;
  final List<_SessionData> sessions;

  const _TimelineDay({required this.date, required this.sessions});

  @override
  Widget build(BuildContext context) {
    final isDark = Theme.of(context).brightness == Brightness.dark;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Padding(
          padding: const EdgeInsets.symmetric(vertical: 12),
          child: Text(
            date,
            style: GoogleFonts.inter(
              fontSize: 13,
              fontWeight: FontWeight.w700,
              color: AppTheme.textSecondaryLight,
            ),
          ),
        ),
        ...sessions.map((s) => _SessionCard(session: s)),
      ],
    );
  }
}

class _SessionCard extends StatelessWidget {
  final _SessionData session;
  const _SessionCard({required this.session});

  @override
  Widget build(BuildContext context) {
    final isDark = Theme.of(context).brightness == Brightness.dark;
    final isCharging = session.type == 'Charging';
    final color =
        isCharging ? AppTheme.primaryGreen : AppTheme.electricBlue;
    final icon = isCharging
        ? Icons.battery_charging_full_rounded
        : Icons.battery_3_bar_rounded;

    return Container(
      margin: const EdgeInsets.only(bottom: 12),
      padding: const EdgeInsets.all(16),
      decoration: BoxDecoration(
        color: isDark ? AppTheme.cardDark : AppTheme.cardLight,
        borderRadius: BorderRadius.circular(18),
        boxShadow: [
          BoxShadow(
            color: Colors.black.withOpacity(0.05),
            blurRadius: 10,
          )
        ],
      ),
      child: Row(
        children: [
          Container(
            width: 44,
            height: 44,
            decoration: BoxDecoration(
              color: color.withOpacity(0.12),
              shape: BoxShape.circle,
            ),
            child: Icon(icon, color: color, size: 22),
          ),
          const SizedBox(width: 14),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Row(
                  mainAxisAlignment: MainAxisAlignment.spaceBetween,
                  children: [
                    Text(
                      session.type,
                      style: GoogleFonts.inter(
                        fontSize: 14,
                        fontWeight: FontWeight.w700,
                        color: isDark ? Colors.white : AppTheme.textPrimaryLight,
                      ),
                    ),
                    Text(
                      session.energy,
                      style: GoogleFonts.inter(
                        fontSize: 14,
                        fontWeight: FontWeight.w700,
                        color: color,
                      ),
                    ),
                  ],
                ),
                const SizedBox(height: 4),
                Text(
                  '${session.start} – ${session.end}',
                  style: GoogleFonts.inter(
                    fontSize: 12,
                    color: isDark
                        ? AppTheme.textSecondaryDark
                        : AppTheme.textSecondaryLight,
                  ),
                ),
                const SizedBox(height: 8),
                Row(
                  children: [
                    _ChipInfo('${session.startSoc}%→${session.endSoc}%',
                        Icons.battery_full_rounded, color),
                    const SizedBox(width: 8),
                    _ChipInfo(
                        session.tempAvg, Icons.thermostat_rounded, Colors.orange),
                  ],
                ),
              ],
            ),
          ),
        ],
      ),
    );
  }
}

class _ChipInfo extends StatelessWidget {
  final String label;
  final IconData icon;
  final Color color;
  const _ChipInfo(this.label, this.icon, this.color);

  @override
  Widget build(BuildContext context) {
    return Container(
      padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 4),
      decoration: BoxDecoration(
        color: color.withOpacity(0.1),
        borderRadius: BorderRadius.circular(8),
      ),
      child: Row(children: [
        Icon(icon, size: 12, color: color),
        const SizedBox(width: 4),
        Text(label,
            style: GoogleFonts.inter(
                fontSize: 11, fontWeight: FontWeight.w600, color: color)),
      ]),
    );
  }
}
