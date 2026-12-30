import 'package:cloud_firestore/cloud_firestore.dart';
import 'package:firebase_auth/firebase_auth.dart';
import 'package:firebase_core/firebase_core.dart';
import '../models/bms_models.dart';

/// Encapsulates Firebase Auth and Cloud Firestore access for the UPS BMS app.
/// Safely checks `Firebase.apps.isNotEmpty` so the app can run in Demo Mode
/// before `flutterfire configure` is executed.
class FirebaseBmsService {
  bool get isInitialized => Firebase.apps.isNotEmpty;

  FirebaseAuth get _auth => FirebaseAuth.instance;
  FirebaseFirestore get _db => FirebaseFirestore.instance;

  User? get currentUser => isInitialized ? _auth.currentUser : null;

  Stream<User?> authStateChanges() {
    if (!isInitialized) return const Stream<User?>.empty();
    return _auth.authStateChanges();
  }

  Future<UserCredential> signInWithEmail({
    required String email,
    required String password,
  }) {
    _requireInitialized();
    return _auth.signInWithEmailAndPassword(
      email: email.trim(),
      password: password,
    );
  }

  Future<UserCredential> registerWithEmail({
    required String email,
    required String password,
    String? displayName,
  }) async {
    _requireInitialized();
    final cred = await _auth.createUserWithEmailAndPassword(
      email: email.trim(),
      password: password,
    );
    final user = cred.user;
    if (user != null) {
      if (displayName != null && displayName.trim().isNotEmpty) {
        await user.updateDisplayName(displayName.trim());
      }
      await _db.collection('users').doc(user.uid).set({
        'email': email.trim(),
        'name': (displayName ?? '').trim().isEmpty
            ? email.trim().split('@').first
            : displayName!.trim(),
        'role': 'user',
        'createdAt': FieldValue.serverTimestamp(),
      }, SetOptions(merge: true));
    }
    return cred;
  }

  Future<void> sendPasswordReset(String email) {
    _requireInitialized();
    return _auth.sendPasswordResetEmail(email: email.trim());
  }

  Future<void> signOut() async {
    if (!isInitialized) return;
    await _auth.signOut();
  }

  /// Real-time stream of `devices/{deviceId}`.
  Stream<BmsDevice?> watchDevice(String deviceId) {
    if (!isInitialized) return const Stream<BmsDevice?>.empty();
    return _db
        .collection('devices')
        .doc(deviceId)
        .snapshots()
        .map((doc) => doc.exists ? BmsDevice.fromFirestore(doc) : null);
  }

  /// Real-time stream of recent telemetry points for charts.
  Stream<List<BmsTelemetryPoint>> watchTelemetry(
    String deviceId, {
    int limit = 100,
    DateTime? since,
  }) {
    if (!isInitialized) return const Stream<List<BmsTelemetryPoint>>.empty();
    Query<Map<String, dynamic>> query = _db
        .collection('devices')
        .doc(deviceId)
        .collection('telemetry');

    if (since != null) {
      query = query.where(
        'timestamp',
        isGreaterThanOrEqualTo: Timestamp.fromDate(since),
      );
    }

    return query
        .orderBy('timestamp', descending: true)
        .limit(limit)
        .snapshots()
        .map((snap) =>
            snap.docs.map(BmsTelemetryPoint.fromFirestore).toList().reversed.toList());
  }

  /// Real-time stream of completed charge/discharge cycles.
  Stream<List<BmsCycle>> watchCycles(String deviceId, {int limit = 50}) {
    if (!isInitialized) return const Stream<List<BmsCycle>>.empty();
    return _db
        .collection('devices')
        .doc(deviceId)
        .collection('cycles')
        .orderBy('endedAt', descending: true)
        .limit(limit)
        .snapshots()
        .map((snap) => snap.docs.map(BmsCycle.fromFirestore).toList());
  }

  /// Real-time stream of BMS threshold alerts.
  Stream<List<BmsAlert>> watchAlerts(String deviceId, {int limit = 50}) {
    if (!isInitialized) return const Stream<List<BmsAlert>>.empty();
    return _db
        .collection('devices')
        .doc(deviceId)
        .collection('alerts')
        .orderBy('createdAt', descending: true)
        .limit(limit)
        .snapshots()
        .map((snap) => snap.docs.map(BmsAlert.fromFirestore).toList());
  }

  Future<void> resolveAlert(String deviceId, String alertId) {
    _requireInitialized();
    return _db
        .collection('devices')
        .doc(deviceId)
        .collection('alerts')
        .doc(alertId)
        .update({'resolved': true});
  }

  Future<void> markAllAlertsResolved(
    String deviceId,
    List<String> unresolvedAlertIds,
  ) async {
    _requireInitialized();
    if (unresolvedAlertIds.isEmpty) return;
    final batch = _db.batch();
    final alertsCol =
        _db.collection('devices').doc(deviceId).collection('alerts');
    for (final id in unresolvedAlertIds) {
      batch.update(alertsCol.doc(id), {'resolved': true});
    }
    await batch.commit();
  }

  void _requireInitialized() {
    if (!isInitialized) {
      throw StateError(
        'Firebase is not configured yet. Run `flutterfire configure` first.',
      );
    }
  }
}
