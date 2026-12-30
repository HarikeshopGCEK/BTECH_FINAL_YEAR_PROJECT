import 'package:flutter/material.dart';
import 'package:google_fonts/google_fonts.dart';
import 'package:provider/provider.dart';
import '../models/bms_models.dart';
import '../providers/bms_provider.dart';
import '../theme/app_theme.dart';
import '../widgets/common_widgets.dart';

class AlertsScreen extends StatefulWidget {
  const AlertsScreen({super.key});

  @override
  State<AlertsScreen> createState() => _AlertsScreenState();
}

class _AlertsScreenState extends State<AlertsScreen>
    with SingleTickerProviderStateMixin {
  int _filterIndex = 0;
  late TabController _tabCtrl;
  final filters = ['All', 'Critical', 'Warning', 'Info'];

  @override
  void initState() {
    super.initState();
    _tabCtrl = TabController(length: filters.length, vsync: this);
    _tabCtrl.addListener(() {
      if (!_tabCtrl.indexIsChanging) {
        setState(() => _filterIndex = _tabCtrl.index);
      }
    });
  }

  @override
  void dispose() {
    _tabCtrl.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final isDark = Theme.of(context).brightness == Brightness.dark;
    final textColor = isDark ? Colors.white : AppTheme.textPrimaryLight;

    return Scaffold(
      appBar: AppBar(
        title: const Text('Alerts'),
        leading: Navigator.of(context).canPop()
            ? IconButton(
                icon:
                    Icon(Icons.arrow_back_ios_new_rounded, color: textColor),
                onPressed: () => Navigator.pop(context),
              )
            : null,
        actions: [
          IconButton(
            icon: const Icon(Icons.done_all_rounded, color: AppTheme.primaryGreen),
            onPressed: () async {
              await context.read<BmsProvider>().markAllAlertsResolved();
              if (context.mounted) {
                ScaffoldMessenger.of(context).showSnackBar(
                  const SnackBar(content: Text('All alerts marked resolved')),
                );
              }
            },
            tooltip: 'Mark All Resolved',
          ),
        ],
        bottom: TabBar(
          controller: _tabCtrl,
          labelColor: AppTheme.primaryGreen,
          unselectedLabelColor: isDark ? Colors.white54 : Colors.grey,
          indicatorColor: AppTheme.primaryGreen,
          labelStyle:
              GoogleFonts.inter(fontSize: 13, fontWeight: FontWeight.w600),
          tabs: filters.map((f) => Tab(text: f)).toList(),
        ),
      ),
      body: TabBarView(
        controller: _tabCtrl,
        children: [
          _AlertsList(filter: null),
          _AlertsList(filter: AlertSeverity.critical),
          _AlertsList(filter: AlertSeverity.warning),
          _AlertsList(filter: AlertSeverity.info),
        ],
      ),
      floatingActionButton: FloatingActionButton.extended(
        onPressed: () {},
        backgroundColor: AppTheme.primaryGreen,
        icon: const Icon(Icons.settings_rounded, color: Colors.white),
        label: Text('Alert Rules',
            style:
                GoogleFonts.inter(color: Colors.white, fontWeight: FontWeight.w600)),
      ),
    );
  }
}

class _AlertsList extends StatelessWidget {
  final AlertSeverity? filter;

  const _AlertsList({this.filter});

  @override
  Widget build(BuildContext context) {
    final bms = context.watch<BmsProvider>();
    final alerts = filter == null
        ? bms.alerts
        : bms.alerts.where((a) => a.severity == filter).toList();
    if (alerts.isEmpty) {
      return Center(
        child: Column(
          mainAxisAlignment: MainAxisAlignment.center,
          children: [
            Icon(Icons.notifications_off_outlined,
                size: 56,
                color: Theme.of(context).brightness == Brightness.dark
                    ? Colors.white24
                    : Colors.black26),
            const SizedBox(height: 16),
            Text('No alerts',
                style: GoogleFonts.inter(
                    fontSize: 16, color: Colors.grey)),
          ],
        ),
      );
    }
    return ListView.builder(
      padding: const EdgeInsets.all(20),
      itemCount: alerts.length,
      itemBuilder: (_, i) {
        final a = alerts[i];
        return GestureDetector(
          onTap: a.resolved ? null : () => bms.resolveAlert(a.id),
          child: AlertTile(
            title: a.title,
            description: a.description,
            time: formatRelativeTime(a.createdAt),
            severity: a.severity,
            resolved: a.resolved,
          ),
        );
      },
    );
  }
}
