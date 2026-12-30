import 'package:flutter/material.dart';
import 'package:google_fonts/google_fonts.dart';
import 'package:provider/provider.dart';
import '../providers/bms_provider.dart';
import '../theme/app_theme.dart';
import '../widgets/common_widgets.dart';

class BatteryDetailsScreen extends StatelessWidget {
  const BatteryDetailsScreen({super.key});

  @override
  Widget build(BuildContext context) {
    final isDark = Theme.of(context).brightness == Brightness.dark;
    final textColor = isDark ? Colors.white : AppTheme.textPrimaryLight;
    final bms = context.watch<BmsProvider>();
    final device = bms.device;

    return Scaffold(
      appBar: AppBar(
        title: const Text('Battery Details'),
        leading: IconButton(
          icon: Icon(Icons.arrow_back_ios_new_rounded, color: textColor),
          onPressed: () => Navigator.pop(context),
        ),
        actions: [
          IconButton(
            icon: const Icon(Icons.refresh_rounded, color: AppTheme.primaryGreen),
            onPressed: () {
              bms.refreshStreams();
              ScaffoldMessenger.of(context).showSnackBar(
                const SnackBar(
                  content: Text('Telemetry refreshed'),
                  duration: Duration(seconds: 1),
                ),
              );
            },
          ),
        ],
      ),
      body: SingleChildScrollView(
        padding: const EdgeInsets.all(20),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            // Pack Information
            const SectionHeader(title: 'Pack Information'),
            const SizedBox(height: 14),
            BmsCard(
              child: Column(
                children: [
                  _PackInfoRow(
                      'Voltage',
                      '${device.packVoltageV.toStringAsFixed(2)} V',
                      Icons.electric_bolt,
                      AppTheme.electricBlue),
                  const Divider(height: 24),
                  _PackInfoRow(
                      'Current',
                      '${device.currentA.toStringAsFixed(2)} A',
                      Icons.compress_rounded,
                      AppTheme.primaryGreen),
                  const Divider(height: 24),
                  _PackInfoRow(
                      'Power',
                      '${device.powerW.toStringAsFixed(1)} W',
                      Icons.power_rounded,
                      AppTheme.warningOrange),
                  const Divider(height: 24),
                  _PackInfoRow(
                      'Temperature',
                      '${device.avgTempC.toStringAsFixed(1)} °C',
                      Icons.thermostat_rounded,
                      AppTheme.criticalRed),
                  const Divider(height: 24),
                  _PackInfoRow(
                      'Capacity',
                      '${device.capacityAh.toStringAsFixed(1)} Ah',
                      Icons.battery_full_rounded,
                      AppTheme.primaryGreen),
                  const Divider(height: 24),
                  _PackInfoRow(
                      'Cycle Count',
                      '${device.cycleAge}',
                      Icons.loop_rounded,
                      AppTheme.electricBlue),
                  const Divider(height: 24),
                  _PackInfoRow(
                      'Chemistry',
                      device.chemistry,
                      Icons.science_outlined,
                      Colors.purple),
                ],
              ),
            ),
            const SizedBox(height: 24),

            // Individual Cell Monitoring (3S or dynamic cell count from Firestore)
            const SectionHeader(title: 'Individual Cell Monitoring'),
            const SizedBox(height: 14),

            if (device.cells.isEmpty)
              const BmsCard(
                child: Text('Waiting for cell telemetry from BMS...'),
              )
            else
              GridView.count(
                crossAxisCount: 2,
                shrinkWrap: true,
                physics: const NeverScrollableScrollPhysics(),
                mainAxisSpacing: 12,
                crossAxisSpacing: 12,
                childAspectRatio: 1.3,
                children: device.cells
                    .map((cell) => _CellCard(
                          number: cell.id,
                          voltage: cell.voltageV,
                          temp: cell.tempC,
                          status: cell.status,
                        ))
                    .toList(),
              ),
            const SizedBox(height: 24),

            // Cell Balancing
            const SectionHeader(title: 'Cell Balancing'),
            const SizedBox(height: 14),
            BmsCard(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Row(
                    mainAxisAlignment: MainAxisAlignment.spaceBetween,
                    children: [
                      Text('Balancing Status',
                          style: GoogleFonts.inter(
                              fontSize: 15,
                              fontWeight: FontWeight.w600,
                              color: textColor)),
                      Container(
                        padding: const EdgeInsets.symmetric(
                            horizontal: 12, vertical: 4),
                        decoration: BoxDecoration(
                          color: (device.balancingActive
                                  ? AppTheme.primaryGreen
                                  : Colors.grey)
                              .withOpacity(0.12),
                          borderRadius: BorderRadius.circular(20),
                        ),
                        child: Text(
                            device.balancingActive
                                ? 'Active (Δ${device.cellVoltageSpreadMv.toStringAsFixed(0)} mV)'
                                : 'Balanced',
                            style: GoogleFonts.inter(
                                fontSize: 12,
                                fontWeight: FontWeight.w600,
                                color: device.balancingActive
                                    ? AppTheme.primaryGreen
                                    : Colors.grey)),
                      ),
                    ],
                  ),
                  const SizedBox(height: 20),
                  ...device.cells.asMap().entries.map((entry) {
                    final cell = entry.value;
                    final barVal = ((cell.voltageV - 2.8) / (4.2 - 2.8))
                        .clamp(0.0, 1.0);
                    final color = cell.status == 'Critical'
                        ? AppTheme.criticalRed
                        : cell.status == 'Warning'
                            ? AppTheme.warningOrange
                            : AppTheme.primaryGreen;
                    return Padding(
                      padding: EdgeInsets.only(
                          bottom: entry.key == device.cells.length - 1 ? 0 : 14),
                      child: LabeledProgressBar(
                        label: 'Cell ${cell.id} (${cell.socPct.toStringAsFixed(0)}% SOC)',
                        value: barVal,
                        color: color,
                        displayValue: '${cell.voltageV.toStringAsFixed(2)} V',
                      ),
                    );
                  }),
                ],
              ),
            ),
            const SizedBox(height: 20),
          ],
        ),
      ),
    );
  }
}

class _PackInfoRow extends StatelessWidget {
  final String label;
  final String value;
  final IconData icon;
  final Color color;

  const _PackInfoRow(this.label, this.value, this.icon, this.color);

  @override
  Widget build(BuildContext context) {
    final isDark = Theme.of(context).brightness == Brightness.dark;
    return Row(
      children: [
        Container(
          width: 36,
          height: 36,
          decoration: BoxDecoration(
            color: color.withOpacity(0.12),
            borderRadius: BorderRadius.circular(10),
          ),
          child: Icon(icon, color: color, size: 18),
        ),
        const SizedBox(width: 14),
        Expanded(
          child: Text(
            label,
            style: GoogleFonts.inter(
              fontSize: 14,
              color: isDark
                  ? AppTheme.textSecondaryDark
                  : AppTheme.textSecondaryLight,
            ),
          ),
        ),
        Text(
          value,
          style: GoogleFonts.inter(
            fontSize: 15,
            fontWeight: FontWeight.w700,
            color: isDark ? Colors.white : AppTheme.textPrimaryLight,
          ),
        ),
      ],
    );
  }
}

class _CellCard extends StatelessWidget {
  final int number;
  final double voltage;
  final double temp;
  final String status;

  const _CellCard({
    required this.number,
    required this.voltage,
    required this.temp,
    required this.status,
  });

  Color get _statusColor {
    switch (status) {
      case 'Warning':
        return AppTheme.warningOrange;
      case 'Critical':
        return AppTheme.criticalRed;
      default:
        return AppTheme.primaryGreen;
    }
  }

  @override
  Widget build(BuildContext context) {
    final isDark = Theme.of(context).brightness == Brightness.dark;
    return Container(
      padding: const EdgeInsets.all(16),
      decoration: BoxDecoration(
        color: isDark ? AppTheme.cardDark : AppTheme.cardLight,
        borderRadius: BorderRadius.circular(20),
        border: Border.all(
          color: _statusColor.withOpacity(0.3),
          width: 1.5,
        ),
        boxShadow: [
          BoxShadow(
            color: Colors.black.withOpacity(0.05),
            blurRadius: 10,
            offset: const Offset(0, 2),
          ),
        ],
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            mainAxisAlignment: MainAxisAlignment.spaceBetween,
            children: [
              Text(
                'Cell $number',
                style: GoogleFonts.inter(
                  fontSize: 13,
                  fontWeight: FontWeight.w700,
                  color: isDark ? Colors.white : AppTheme.textPrimaryLight,
                ),
              ),
              Container(
                width: 8,
                height: 8,
                decoration: BoxDecoration(
                  color: _statusColor,
                  shape: BoxShape.circle,
                  boxShadow: [
                    BoxShadow(color: _statusColor.withOpacity(0.4), blurRadius: 6),
                  ],
                ),
              ),
            ],
          ),
          const Spacer(),
          Text(
            '${voltage.toStringAsFixed(2)} V',
            style: GoogleFonts.inter(
              fontSize: 20,
              fontWeight: FontWeight.w800,
              color: _statusColor,
            ),
          ),
          const SizedBox(height: 4),
          Text(
            '${temp.toStringAsFixed(1)}°C',
            style: GoogleFonts.inter(
              fontSize: 12,
              color: isDark
                  ? AppTheme.textSecondaryDark
                  : AppTheme.textSecondaryLight,
            ),
          ),
        ],
      ),
    );
  }
}
