const admin = require("firebase-admin");
const { logger } = require("firebase-functions");
const { onValueCreated } = require("firebase-functions/v2/database");

admin.initializeApp();

exports.onHomeEvent = onValueCreated(
  { ref: "/homes/{homeId}/events/{eventId}", region: "asia-southeast1" },
  async (event) => {
    const data = event.data.val() || {};
    if (!shouldNotify(data)) return;
    const homeId = event.params.homeId;
    const recipients = await memberUids(homeId);
    const registrations = (await Promise.all(recipients.map(readTokens))).flat();
    if (registrations.length === 0) return;
    const response = await admin.messaging().sendEachForMulticast({
      tokens: registrations.map(({ token }) => token),
      notification: { title: notificationTitle(data), body: "Mở ứng dụng Smart Home để xem chi tiết." },
      data: { homeId: String(homeId), eventId: String(event.params.eventId), eventType: String(data.type || "home.event") },
      android: { priority: "high" }
    });
    const removals = [];
    response.responses.forEach((result, index) => {
      const code = result.error && result.error.code;
      if (code === "messaging/registration-token-not-registered" || code === "messaging/invalid-registration-token") {
        const registration = registrations[index];
        removals.push(admin.database().ref(`pushTokens/${registration.uid}/${registration.tokenId}`).remove());
      }
    });
    await Promise.all(removals);
    logger.info("Sent home event notifications", { homeId, eventId: event.params.eventId, sent: response.successCount, failed: response.failureCount });
  }
);

function shouldNotify(data) {
  const type = String(data.type || "");
  return type === "access.denied" || type === "access.granted" || type === "safety.fall" || type === "security.alarm";
}

function notificationTitle(data) {
  switch (String(data.type || "")) {
    case "access.denied": return "Cảnh báo truy cập";
    case "access.granted": return "Sự kiện cửa";
    case "safety.fall": return "Cảnh báo an toàn";
    default: return "Cảnh báo nhà thông minh";
  }
}

async function memberUids(homeId) {
  const snapshot = await admin.database().ref(`homes/${homeId}`).once("value");
  const home = snapshot.val() || {};
  const uids = new Set(Object.keys(home.members || {}));
  if (typeof home.owner === "string") uids.add(home.owner);
  if (typeof home.ownerUid === "string") uids.add(home.ownerUid);
  return [...uids];
}

async function readTokens(uid) {
  const snapshot = await admin.database().ref(`pushTokens/${uid}`).once("value");
  const values = snapshot.val() || {};
  return Object.entries(values)
    .filter(([, value]) => value && typeof value.token === "string" && value.token.length > 20)
    .map(([tokenId, value]) => ({ uid, tokenId, token: value.token }));
}
