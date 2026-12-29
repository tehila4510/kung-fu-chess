# Server Design & High-Scale Architecture — KungFuChessServer

מסמך זה בונה על הארכיטקטורה הקיימת של KungFuChessServer (event loop יחיד מבוסס websocketpp + Asio, `ConnectionRegistry` / `RoomManager` / `MatchCoordinator`, SQLite + bcrypt, tick loop של 50ms) וממפה איך היא צריכה להתפתח כדי לתמוך ב-100 מיליון משתמשים רשומים ו-10 מיליון משתמשים פעילים בו-זמנית.

---

## רכיבי המערכת

| רכיב | תפקיד | קיים / חדש |
|---|---|---|
| **Load Balancer / Entry Point** | מקבל חיבורי WebSocket חדשים ומפנה אותם ל-Edge container זמין (round-robin או least-connections) | חדש |
| **Edge Container** | מחזיק את חיבורי ה-WebSocket מול הקליינטים. **לא** מריץ לוגיקת משחק — רק מעביר הודעות ל/מ-Redis Pub/Sub. שכבה זו היא בפועל הרחבה של `ConnectionRegistry` הקיים | הרחבה של רכיב קיים |
| **Authoritative Container** | מריץ את לוגיקת המשחק בפועל לחדרים שהוא אחראי עליהם — `RoomManager`, `MatchCoordinator`, tick loop, `RuleEngine` | קיים (זה בעצם השרת המונוליטי הנוכחי, רק שכעת "בעלים" של תת-קבוצת חדרים ולא כל התעבורה) |
| **`ConnectionRegistry`** | ניהול חיבורי WebSocket פעילים. ברמת Edge — ניהול החיבור הפיזי לקליינט | קיים |
| **`RoomManager`** | מחזיק את מפת החדרים הפעילים (`rooms_`) בזיכרון, כולל יצירה/מחיקה. דורש הגנת concurrency משלו (סעיף 5) | קיים |
| **`MatchCoordinator`** | מאצ'מייקינג מבוסס ELO. **דורש שינוי אמיתי**: כרגע זה `std::map` מקומי בתוך תהליך יחיד — במודל מבוזר, תור המאצ'מייקינג חייב להיות **גלובלי** (משותף לכל ה-containers), לא פנימי לכל אחד בנפרד. הפתרון: Redis Sorted Set גלובלי לפי ELO, ו-worker (יכול לרוץ על כל container) שמושך זוגות מהתור ומקצה אותם ל-authoritative container פנוי | קיים, **דורש עיצוב מחדש לשכבה המבוזרת** |
| **`RuleEngine`** | חוקי המשחק — תלות משותפת, מקומפלת לשני הבינרים (client + server). ללא שינוי בעולם המבוזר, ממשיך לשמש גם לחיזוי לקוח (client-side prediction) וגם כמקור האמת בצד ה-authoritative | קיים, ללא שינוי |
| **Redis** | ארבעה תפקידים נפרדים: (1) Pub/Sub relay בין Edge ל-Authoritative (סעיף 2), (2) מיפויי ניתוב `userId->edge_container_id` / `roomId->authoritative_container_id`, (3) heartbeat/TTL keys לזיהוי קריסות (סעיף 6), (4) תור מאצ'מייקינג גלובלי (Sorted Set)<br><br>**הערה — NATS מול Redis Pub/Sub:** המסמך המקורי (KamaTech) מציע את שתיהן כאופציות שקולות ("NATS / Redis PubSub"). נבחר Redis Pub/Sub מהסיבות הבאות: (1) כבר בשימוש אצלנו לכל שאר התפקידים — routing, matchmaking queue, heartbeat/TTL — הוספת NATS מוסיפה רכיב תשתית נפרד לתחזוקה בלי צורך אמיתי. (2) state המשחק אפמרי ומתעדכן כל 50ms — הודעה שאבדה מתוקנת ב-snapshot הבא, כך שה-persistence guarantee של NATS JetStream לא נותן ערך שמצדיק את המורכבות הנוספת. | חדש |
| **PostgreSQL (Master + Replicas)** | מחליף את SQLite — נתוני משתמשים, אימות, היסטוריית ELO (סעיף 1) | מחליף רכיב קיים |
| **Kubernetes / K3s** | אורקסטרציה: ניהול מחזור חיים של containers, autoscaling לפי כלל ה-70%, health checks | חדש |

**זרימת חיבור מקצה לקצה** (כדי לראות איך הרכיבים מתחברים): קליינט → Load Balancer → Edge Container (מוקצה) → רישום ב-Redis (`userId -> edge_container_id`) → הצטרפות/יצירת חדר דרך `MatchCoordinator` (מול תור ה-Redis הגלובלי) → שיוך ל-Authoritative Container → כל מהלך עובר Edge → Redis Pub/Sub → Authoritative → חזרה.

---

## 1. מסד נתונים — 100 מיליון משתמשים רשומים

**SQLite לא מתאים בסקאלה הזו**, משתי סיבות קונקרטיות:
- **Single-writer**: כתיבה אחת בו-זמנית לכל הקובץ. גם אם רק 0.01% מ-10M המשתמשים הפעילים כותבים בו-זמנית (רישום, עדכון ELO), זה כבר צוואר בקבוק.
- **קובץ מקומי**: אין דרך טבעית לגשת אליו מכמה containers שרצים על מכונות שונות.

**הפתרון: PostgreSQL, אבל בהדרגה.**
- שלב ראשון: **Master יחיד**, בלי Sharding, בלי Read Replicas. פשוט DB מבוזר-רשתית במקום קובץ מקומי. זה כבר פותר את הבעיה המיידית (גישה מ-containers מרובים).
- **סכמת `users` (מימוש נוכחי):** `username TEXT PRIMARY KEY`; `password_hash`; `rating`; ו-`user_id BIGSERIAL NOT NULL` עם אינדקס ייחודי `users_user_id_uidx`. ה-PK נשאר `username` (login/wire); `user_id` הוא הזהות היציבה ל-Redis (תור מאצ'מייקינג, מיפויי ניתוב, session tickets) ולזיהוי מושב ב-soft-reconnect (`MatchRoom` שומר `userId` למושב; `username` לתצוגה/לוג בלבד). DB קיים משלב 1 מקבל `ALTER TABLE users ADD COLUMN IF NOT EXISTS user_id BIGSERIAL` ב-`ensureSchema`.
- שלב שני (רק כשיש בעיית ביצועים נמדדת): **Read Replicas** לשאילתות קריאה תכופות (התחברות, בדיקת פרופיל, לוח דירוגים) — אלה נפח גבוה אבל לא קריטיות ל-consistency מיידי.
- שלב שלישי (רק בסקאלה אמיתית של 100M+ רשומים פעילים): **Sharding לפי `user_id`**. זו מלכודת נפוצה להתחיל איתו מוקדם מדי — זה מוסיף complexity תפעולי עצום (JOINs חוצי-shard, transactions מורכבות) שלא נחוץ עד שבאמת נתקלים בקיר.
- **היסטוריית משחקים (`move-log`)** — מופרדת מהיום הראשון לטבלה/DB נפרד. זה נפח נתונים שגדל בלי הפסקה ולא צריך לפגוע בביצועי הטבלאות התפעוליות (users, rooms).

**למה זה משנה לפרויקט שלך:** ה-`bcrypt`+SQLite auth הקיים יעבור להיות שכבת auth מול PostgreSQL עם אותו ממשק בערך — זה שינוי בשכבת ה-persistence, לא בלוגיקת האימות עצמה.

---

## 2. ניתוב בין שרתים — 10 מיליון משתמשים בו-זמנית

שרת בודד לא מספיק — לא רק מבחינת עומס חישובי, אלא כי תהליך יחיד לא יכול להחזיק את כל 10M החיבורים הפתוחים (מגבלות מערכת הפעלה, זיכרון, ורוחב הפס של NIC בודד).

**הפתרון: Horizontal Scaling** — הרבה מופעי container זהים, כל אחד מריץ את אותו קוד (כולל את ה-`RoomManager` הקיים), מנוהלים ע"י אורקסטרטור (Kubernetes/K3s).

הבעיה שבאמת קשה כאן היא לא "כמה containers" אלא: **שחקן A מחובר ל-container 3, שחקן B מחובר ל-container 7, ושניהם רוצים לשחק באותו חדר. איך זה עובד?**

**הפתרון הנבחר: Message Relay בין containers — לא Redirect.**

נשקלה גם אופציה של Redirect (Gateway בודק איפה החדר רץ ומחזיר לקליינט הוראת reconnect לכתובת אחרת), אבל היא נפסלת: במשחק real-time תחרותי, סגירת WebSocket ו-handshake מחדש היא הפרעה בזמן אמת בדיוק ברגע הרגיש ביותר (הצטרפות לחדר/תחילת משחק). זו הסיבה שתשתיות gaming רציניות (Photon, Agones וכו') כמעט לעולם לא עושות redirect ברמת session — הן עושות relay.

**חלוקת תפקידים בין שני סוגי containers:**
- **Edge/Gateway container** — זה שהקליינט מחובר אליו ישירות (WebSocket). תפקידו היחיד: לקבל הודעות מהקליינט ולפרסם אותן ל-channel של החדר, ולקבל broadcast מה-channel ולשדר הלאה לקליינט. **לא מחזיק לוגיקת משחק בכלל.**
- **Authoritative container** — ה-container שבאמת "מחזיק" את החדר: מריץ עליו את ה-`RoomManager`/`MatchCoordinator`/tick loop, ה-state האמיתי חי שם.

**זרימת הודעה (שחקן שולח מהלך):**
1. קליינט → Edge container שהוא מחובר אליו (WebSocket) — החיבור הזה לא משתנה לכל אורך המשחק.
2. Edge container מפרסם ל-Redis Pub/Sub לערוץ `room:{roomId}`.
3. ה-Authoritative container של אותו חדר מאזין לערוץ, מעבד את המהלך דרך ה-`RuleEngine`, מעדכן state.
4. משדר state עדכני חזרה לערוץ `room:{roomId}:updates`.
5. כל ה-Edge containers עם שחקנים/צופים בחדר הזה מאזינים, ומעבירים הלאה ב-WebSocket לקליינטים שלהם.

**מיפוי ב-Redis** (לא לצורך redirect, אלא לניתוב הודעות):
1. `roomId -> authoritative_container_id` — לאיזה ערוץ Pub/Sub Edge containers צריכים לפרסם/להאזין.
2. `userId -> edge_container_id` — למי לשדר updates.

**הפרדה בין Matchmaking ל-Allocation:**

שתי אחריויות נפרדות לוגית, גם אם לא שירותים נפרדים בשלב זה:
- **Matchmaking** — מי משחק נגד מי (ELO pairing מתוך Redis Sorted Set)
- **Allocation** — על איזה Authoritative container ירוץ החדר שנוצר

אחרי שנמצא זוג ב-`MatchCoordinator`, קריאה נפרדת (פונקציה/מודול ייעודי) בוחרת container פנוי — בשלב ראשון round-robin פשוט על רשימת containers רשומים ב-Redis, בהמשך ניתן להרחיב ל-load-aware (מפת `container_id -> current_load`). ההפרדה הלוגית הזו היא שמאפשרת בעתיד לחלץ Game Allocator לשירות נפרד (סעיף 7) בלי re-write.

**אימות גישה לחדר (Session Ticket):**

מיפוי `roomId -> authoritative_container_id` בלבד לא מספיק כדי למנוע שחקן מלנסות "להצטרף" לחדר שהוא לא חלק ממנו — הצטרפות דורשת רק לדעת/לנחש `roomId`. הפתרון: כשה-`MatchCoordinator`/`RoomManager` מקצה שחקן לחדר, הוא מנפיק לו **session ticket** — token חתום (HMAC, תפוגה קצרה) שמקושר ל-`userId` ול-`roomId` הספציפיים, ומועבר ללקוח יחד עם פרטי החיבור. ה-Edge container מאמת את ה-ticket **לפני** שהוא מקשר את חיבור ה-WebSocket לחדר (לא רק בזמן ה-handshake הראשוני מול Auth) — ודוחה חיבור שה-ticket שלו חסר, פג תוקף, או לא תואם לחדר/שחקן שהוא מוצג עבורם. כדי למנוע שימוש חוזר ב-ticket שדלף (חיבור שני ממכשיר אחר עם אותו token תוך חלון התוקף), ה-ticket מסומן כ"נוצל" ב-Redis (מפתח עם TTL קצר) בפעם הראשונה שהוא מאומת בהצלחה, וכל ניסיון נוסף להשתמש בו נדחה גם אם עוד לא פג.

**Redis Pub/Sub מול NATS:** Redis Pub/Sub הוא fire-and-forget בלי persistence — וזה מספיק כאן, כי state המשחק ממילא אפמרי ומבוסס tick (הודעה שאבדה מתוקנת ב-snapshot הבא). NATS JetStream נותן persistence אך זו תוספת מורכבות מיותרת למשחק שמתעדכן כל 50ms ממילא.

**Step 3 MVP — אובדן פקודת מהלך ב-Pub/Sub (החלטה נעולה, לא oversight):** fire-and-forget חל גם על כיוון Edge → Authoritative (`room:{roomId}`). אם פקודת מהלך (seated move) מתפרסמת בזמן שה-Authoritative לא מאזין (ירידה רגעית / race לפני `SUBSCRIBE`), ההודעה נעלמת בשקט — בלי ack, בלי retry, בלי resync. זה **שונה** משידורי state ב-`room:{roomId}:updates`, ששם tick של 50ms מרענן state ישן באופן טבעי. מהלך שנפל אינו self-healing באותו אופן: השחקן לא מקבל שגיאה, רק "תקיעה" לכאורה. מקבלים את הסיכון הזה במכוון ל-MVP של Step 3. אם אובדן מהלכים יהפוך לבעיה נצפית, הדבר **הראשון** להעריך הוא Redis Streams (אותה תלות Redis; consumer-group עם ack/replay) — ורק אחר כך לשקול NATS JetStream (תשתית חדשה).

**עלות latency:** hop נוסף דרך Redis Pub/Sub הוא טיפוסית 1-3ms — זניח מול tick של 50ms.

**התאמה לקוד הקיים:** ה-`IFrameStateSource`/`IBoardInput` בצד קליינט נשארים ללא שינוי — הקליינט לא יודע ואין לו צורך לדעת שקיים relay. כל השינוי בצד שרת, וטבעי כהמשך לפירוק שכבר בוצע מ-God Object ל-`ConnectionRegistry`/`RoomManager`/`MatchCoordinator` נפרדים: כעת ה-`ConnectionRegistry` בעצם הופך לשכבת ה-Edge, וה-`RoomManager`/`MatchCoordinator` לשכבת ה-Authoritative.

---

## 3. נפח תעבורת רשת

חישוב: 10M משתמשים פעילים, צעד ממוצע כל 2 שניות = **5 מיליון הודעות בשנייה** (כיוון אחד). עם הודעת JSON ממוצעת של ~300 בייט: **~1.5GB/s ≈ 12 Gbps**.

**זה הרבה או מעט?** בהקשר של תשתית ענן רצינית — **לא אסטרונומי**. רוחב פס בין datacenters/CDN גדולים נמדד ב-Gbps-Tbps. 12Gbps זה משהו ש-load balancer רגיל + K8s cluster סופגים בקלות, **בתנאי שהתעבורה מפוזרת נכון** בין containers רבים ולא עוברת דרך צוואר בקבוק מרכזי אחד.

המסקנה המעשית: זה בר-ביצוע כל עוד הארכיטקטורה מבוזרת אמיתית (וזו הסיבה שה-Horizontal Scaling בסעיף 2 קריטי, לא רק "נחמד שיהיה"). נקודה נוספת ששווה לזכור: JSON טקסטואלי הוא לא היעיל ביותר; פרוטוקול בינארי מכווץ (כמו Protocol Buffers) יכול לצמצם את הנפח משמעותית — אבל זה אופטימיזציה לשלב מאוחר יותר, לא דרישת יסוד.

---

## 4. משחק קצר (30-90 שניות) — מה זה אומר על תפקיד ה-Docker

זו השאלה המעניינת ביותר, כי היא קובעת את **אופי** ה-containers, לא רק את הכמות שלהם.

משחק שנמשך 30-90 שניות אומר שה-container שמריץ אותו הוא כמעט **stateless מבחינת lifecycle**:

- **Container לא "מארח" שחקן לאורך זמן** — הוא מארח *חדר*, וחייו של החדר קצרים. ברגע שהמשחק נגמר, אין state כבד שנשאר תלוי.
- **Autoscaling אגרסיבי הוא זול**: container חדש שנכנס לפעולה (למשל לפי כלל ה-70% ניצולת) "נכנס לתפקיד" בלי צורך למשוך state ישן — הוא פשוט מתחיל לקלוט חדרים חדשים.
- **Sticky routing נדרש רק לרמת החדר, לא לרמת המשתמש**. אין הצדקה לקשור שחקן ל-container ספציפי לטווח ארוך (כמו בדפדפן עם session ארוך) — רק לחיי החדר הבודד שהוא משתתף בו כרגע.
- **Failover זול יחסית**: אם container נופל באמצע משחק, "העלות" של forfeit + reconnect לחדר חדש קטנה יחסית, כי גם ככה המשחק לא היה אמור להימשך זמן רב. זה שונה מהותית מ-architecture שצריך לשמור session state למשך שעות (כמו למשל שרת מסחר או ישיבת עבודה משותפת).

**מסקנה תכנונית**: ה-`MatchCoordinator` וה-`RoomManager` הקיימים אצלך כבר בנויים בערך נכון למודל הזה — הם לא נבנו סביב state ארוך-טווח לכל משתמש, אלא סביב מחזור חיים של חדר. השינוי העיקרי הנדרש הוא **חיצוני** לשכבת המשחק: להוסיף שכבת Redis לרישום המיקום, ואת שכבת ה-Edge/Pub-Sub שתוארה בסעיף 2 — לא לשנות את לוגיקת המשחק עצמה.

---

## 5. מודל הסרדים בתוך container — איפה כל דבר רץ

חשוב להפריד בין שלוש רמות מקבילות שקיימות במערכת, כי כל אחת פותרת בעיה אחרת:

**רמה 1 — בין containers (רוחבי, Horizontal Scaling, סעיף 2).**
זה כבר מכוסה: הרבה containers, כל אחד עצמאי. לא קשור ל-threading בתוך container בודד.

**רמה 2 — בין threads בתוך container בודד (אנכי, ניצול ליבות).**
container מקבל הקצאת CPU מ-K8s (לרוב כמה vCPU, לא אחת). **thread יחיד לא יכול לנצל יותר מליבה אחת**, לא משנה כמה vCPU הוקצו — זה עיוות שגם משפיע ישירות על מדד ה-70% שמפעיל autoscaling (thread יחיד יגיע ל-100% ניצול על ליבה בודדת בזמן שליבות אחרות של אותו container פשוט לא בשימוש, וה-HPA "יחשוב" שה-container עמוס מוקדם מדי).

הפתרון: container בודד מריץ **מספר worker threads** (בערך כמספר הליבות שהוקצו לו), וכולם קוראים ל-`io_context::run()` על אותו io_context משותף (Asio תומך בזה ישירות). זה עדיין מודל אסינכרוני מבוסס callbacks — לא thread-per-connection ולא thread-per-room — רק שכעת כמה callbacks יכולים לרוץ במקביל אמיתי על ליבות שונות, במקום ברצף על thread יחיד.

**רמה 3 — בטיחות בתוך חדר בודד (Strand per Room).**
ברגע שיש כמה threads שיכולים "לגעת" בקוד המשחק בו-זמנית, חוזר הסיכון של race condition בדיוק בלוגיקה הכי רגישה (`RuleEngine`, עדכון state). הפתרון של Asio לבעיה הזו הוא **strand**: כל חדר מקבל strand משלו, וה-strand מבטיח שה-handlers של אותו חדר **תמיד** רצים ברצף — אף פעם לא שניים בו-זמנית — גם אם יש הרבה threads פנויים בכללי. חדרים **שונים**, עם strands שונים, כן רצים במקביל אמיתי על threads שונים.

התוצאה: ניצול מלא של כל הליבות שהוקצו ל-container (חדר A על ליבה 1 וחדר B על ליבה 2 בו-זמנית), **בלי `mutex` בלוגיקת המשחק בכלל** — כל חדר "רואה" את עצמו כרץ על thread יחיד, פשוט לא תמיד אותו thread פיזי. זה שומר על העיקרון המקורי (בלי נעילות מורכבות בלוגיקת המשחק) תוך תיקון בעיית ניצול ה-CPU.

**מקרה גבול — מפת החדרים של `RoomManager` עצמו.**
המפה הפנימית שמחזיקה את כל החדרים הפעילים (`rooms_`) היא state **משותף** שנגיש מכמה threads (יצירת חדר חדש, מחיקת חדר שהסתיים) — זה **שונה** מהלוגיקה בתוך חדר בודד, וכן דורש הגנה. שלוש אפשרויות סבירות: `mutex` צר וזול סביב הכנסה/הוצאה בלבד (לא סביב לוגיקת המשחק), מבנה נתונים concurrent (כמו `concurrent_hash_map`), או strand ייעודי ל-`RoomManager` עצמו (נפרד מה-strands של החדרים הבודדים).

**רמה 4 — פעולות חוסמות (bcrypt, DB, hiredis) — thread pool נפרד לגמרי (Step 5).**
`bcrypt` hashing, שאילתות DB, וקריאות hiredis חוסמות הן CPU/IO-heavy, ו**אסור** (ביעד הסופי) שירוצו על אחד מה-worker threads של ה-io_context — אחרת הן יחסמו עיבוד של חדרים אחרים באותו רגע. אלה רצות על thread pool קטן וייעודי (למשל 4-8 threads / `BlockingWorkQueue`), מנותק לגמרי מה-io_context, שמחזיר תוצאה חזרה ל-strand הרלוונטי דרך Asio completion posting.

**החלטת Step 2 (נוכחי):** עד Step 5, כל חנויות ה-Redis של Step 2 (`RedisRoutingStore`, `RedisSessionTicketStore`, `RedisMatchmakingQueue`) נשארות **synchronous hiredis על ה-calling thread** — אותו דפוס כמו `RedisClient` היום. אין להעביר אותן ל-`BlockingWorkQueue` באמצע Step 2.

**רמה 5 — תקשורת בין containers (Redis Pub/Sub, סעיף 2).**
גם ה-I/O מול Redis הוא אסינכרוני על אותו io_context (לא thread נפרד). כשמתקבלת הודעת Pub/Sub על עדכון בחדר מסוים, ה-handler שמטפל בה מ-`post`-ת את העיבוד לתוך ה-strand של אותו חדר ספציפי — לא מעבד ישירות על thread הרשת שקיבל את ההודעה — כדי לשמור על אותה הבטחת סריאליות שכבר קיימת ברמה 3.

**סיכום העיקרון המאחד:** אין thread ייעודי לחדר ואין container ייעודי לחדר. יש מספר threads משותפים לכל ה-container (רמה 2), וה-strand (רמה 3) הוא זה שיוצר את האשליה של "thread יחיד לכל חדר" מבחינת בטיחות — בלי לשלם את המחיר האמיתי של יצירת thread פיזי לכל חדר. פעולות חוסמות (רמה 4) מבודדות לגמרי משם, וגם תקשורת חיצונית (רמה 5) מתכנסת בסוף לאותו strand.

---

## 6. סיבולת תקלות — מה קורה כש-container נופל בלי אזהרה

חשוב להבחין בין שני סוגי כשל, כי הם דורשים טיפול שונה, ולערבב ביניהם יוצר החלטות לא הוגנות (בעיקר סביב ELO):

### 6.1 קריסת Authoritative container (החדר "יתום")

**הבחנה קריטית מול הלוגיקה הקיימת:** ה-forfeit logic הקיים (grace window לשחקן שמתנתק) מתאים ל**ניתוק שחקן** — שם הגיוני שהמנותק "מפסיד", כי זו בעצם בעיה בחיבור שלו. אבל קריסת container היא **כשל שרת**, לא אשמת שחקן — שני השחקנים נפגעים בו-זמנית, ואין דרך הוגנת לקבוע "מי הפסיד" (זה יהיה תלוי רק במי שהחיבור שלו דיווח קודם — שרירותי).

**מדיניות:** קריסת authoritative container → **Void Match** (לא forfeit). בלי שינוי ELO לאף שחקן, הודעה לשניהם, אפשרות להיכנס לתור מחדש. עקבי עם העיקרון מסעיף 4 — משחק כל כך קצר לא מצדיק מנגנון שחזור state מורכב.

**גילוי הקריסה (heartbeat + TTL, לא polling פעיל):**
- מפתח `room:{roomId}:owner_heartbeat` ב-Redis, עם TTL קצר (3-5 שניות), שה-authoritative container מרענן כל שנייה כל עוד החדר חי.
- אם ה-TTL פג — סימן שה-container קרס בלי הזדמנות "לדווח" על עצמו. Edge container שמנסה לפרסם ל-channel ומקבל שקט (או process חיצוני שסורק heartbeats שפגו) מזהה את המצב ומפעיל Void Match.

**מקרה גבול — false positive (לא קריסה אמיתית, רק תקלת רשת מול Redis):**
פספוס רענון heartbeat אחד לא מוכיח שה-container באמת מת — יכול להיות blip רגעי בחיבור שלו מול Redis בלבד, כשה-container עצמו עדיין חי לגמרי ועדיין משרת את השחקנים שכבר מחוברים אליו (במודל שלנו הם מחוברים ל-Edge, לא ישירות ל-Authoritative, אבל ה-Authoritative עדיין "מחזיק" את ה-state של החדר). אם ה-container הזה "מתאושש" אחרי שכבר הוכרז מת והוחלף — הוא עלול להמשיך לחשוב שהוא הבעלים של אותם חדרים, ולנסות לעבד מהלכים במקביל למחליף שלו (split-brain).

**הפתרון: fencing token (generation number).** בכל פעם שcontainer נרשם/נרשם-מחדש כבעלים של heartbeat key עבור חדר, ה-Redis (דרך `INCR`) מנפיק לו מספר generation עולה. כל כתיבה עתידית שהוא מבצע לאותו חדר (עדכון state, שחרור capacity) חייבת לצרף את המספר הזה. ברגע שה-container הוכרז מת והחדר שויך למחליף (עם generation חדש וגבוה יותר), כל כתיבה עם generation ישן נדחית — container ש"קם לתחייה" מזהה שהוא fenced-out ולא יכול לגזול בעלות בחזרה מהמחליף שלו. זה מגן רק על מקרה ה-false-positive; טיפול הקריסה האמיתית (heartbeat + Void Match) לא משתנה.

**Snapshot ל-Redis:** אופציונלי, לא הכרחי בשלב הזה. snapshot קליל (board position, תור, שעונים) כל שנייה יכול לאפשר שחזור עתידי — אבל שחזור אמיתי של state מנוע המשחק הוא מורכב, ולמשחק של 30-90 שניות ה-ROI מוטל בספק מול Void Match פשוט. שווה לדחות את זה עד שיש דרישה קונקרטית למשחקים ארוכים יותר.

### 6.2 קריסת Edge container (מיפויים יתומים)

אותו עיקרון בדיוק: **אין הסתמכות על ניקוי יזום**, כי container שקרס לא מריץ קוד ניקוי לעצמו.

**הפתרון: TTL על המיפוי עצמו, לא cleanup logic נפרד.**
- `userId -> edge_container_id` נשמר ב-Redis עם TTL (למשל 15 שניות).
- ה-Edge container המחזיק בחיבור מרענן את ה-TTL כל 5 שניות (heartbeat), כל עוד החיבור פעיל.
- אם ה-Edge container קורס — הוא מפסיק לרענן, המיפוי פג אוטומטית תוך שניות בודדות, בלי שאף גורם צריך "לנקות" באופן יזום.

**מה קורה בפועל לשחקן:** ה-WebSocket שלו נופל (כי ה-Edge שהחזיק אותו מת) — זה בדיוק התרחיש שה-reconnect grace window הקיים כבר בנוי לטפל בו. הקליינט מזהה ניתוק, מתחבר מחדש ל-Edge container אחר, וזה כותב מיפוי חדש (דורס את הישן, או פשוט ממתין שהישן יפוג).

**הודעות "יתומות":** Redis Pub/Sub הוא ממילא fire-and-forget — אם ה-authoritative מפרסם ל-channel ואין subscriber (Edge מת), פשוט אין שגיאה, ההודעה נעלמת בשקט. אין "כתובת לא קיימת" שגורמת לתקלה — רק broadcast שלא מגיע לאף אחד, עד שהשחקן מתחבר מחדש דרך Edge חדש.

**סיכום העיקרון:** שני המקרים (6.1 ו-6.2) פתורים באותו pattern — heartbeat + TTL, לא ניקוי יזום — ומשלימים ישירות את reconnect logic שכבר קיים בקוד. אין צורך במנגנון חדש לגמרי, רק הרחבה של מה שכבר עובד לשכבות ה-Edge וה-Authoritative.

### 6.3 קריסת ה-process עצמו — למה Strand לא נותן בידוד כשל

חשוב להבהיר נקודה שלא מכוסה ב-6.1/6.2: **Strand קובע רק *סדר* ריצה, לא בידוד כשל.** כל החדרים ב-container חיים באותו process ובאותו memory space. אם קוד בתוך strand אחד קורס — `exception` שלא נתפס, `segmentation fault`, stack overflow — זה מפיל את כל ה-process, ואיתו **את כל שאר החדרים** שרצו עליו, לא רק את זה עם הבאג.

**מה אפשר לעצור:** exceptions רגילים של C++ (למשל `std::out_of_range`, שגיאות לוגיות) — אם עוטפים כל handler של חדר ב-`try/catch`, אפשר לתפוס, לרשום ללוג, ולסגור **רק את החדר הבודד** (Void Match) בלי להפיל את שאר ה-process.

**מה אי אפשר לעצור מבפנים:** `segfault`, memory corruption, stack overflow — אלה undefined behavior ברמת השפה, לא exceptions, ו-`try/catch` לא תופס אותם. זו מגבלה אמיתית של ארכיטקטורת shared-memory ב-C++, אין overhead מלא נגדה.

**המסקנה המעשית — לצמצם רדיוס נזק, לא לנסות למנוע לגמרי:**
- **הגבלת מספר חדרים ל-container** (מאות, לא "כמה שנכנס בזיכרון") — trade-off ישיר מול היעילות שתוארה בסעיף 1: פחות חדרים ל-container אומר יותר containers נדרשים כוללית, אבל קריסה בודדת פוגעת בפחות משחקים בבת אחת.
- **כיסוי בדיקות גבוה על `RuleEngine`** (כבר קיימים 93 טסטים) — מוריד הסתברות, לא מבטל.
- **מנגנון ה-heartbeat/TTL מ-6.1/6.2 הוא בדיוק ה-damage control הרלוונטי כאן**: לא משנה למה ה-process קרס (כולל segfault) — ברגע שה-heartbeat פג, שאר המערכת מזהה ומכריזה Void Match על כל החדרים שהיו עליו. המנגנון שכבר תוכנן מכסה את התוצאה, גם אם לא את הסיבה.

### 6.4 כשל PostgreSQL

עד כה (6.1-6.3) כוסתה קריסת containers של המשחק בזמן אמת. כשל ב-**PostgreSQL** הוא סוג תקלה נפרד — לא נוגע לחדרים חיים, אלא לנתיב ה-persistence (auth, ELO, היסטוריה) — ודורש תשובה משלו, כי המסמך המקורי (וההנחיה מהצוות) דורשים תוכנית מפורשת לכשל שרת **וגם** מסד נתונים.

בהינתן ה-Master היחיד משלב 1 (בלי sharding בשלב הזה, לפי סדר העדיפויות שנקבע), יש לתכנן קדימה לפחות ל-**Read Replica אחד** גם אם הוא לא ממומש עדיין בפועל, כדי שסיפור הכשל יהיה שלם:

- **כשל Read Replica (המקרה הקל):** replica שנופל מוסר בפשטות ממאגר הניתוב לקריאות (health-check), וקריאות לאותו shard/DB ממשיכות מול הreplicas הנותרים. אין השפעה על נתיב הכתיבה.
- **כשל ה-Master עצמו (המקרה שדורש תוכנית):** אובדן ה-Master דורש promotion של אחד ה-replicas ל-Master חדש — אוטומטית (כלי failover ייעודי) או ידנית (על-ידי on-call), תלוי בבשלות התפעולית בשלב הזה. **חלון ה-promotion** (הזמן בין נפילת ה-Master הישן לזמינות הכתיבה של החדש) הוא הפער הקריטי — כל כתיבה (למשל עדכון ELO) שמנסה לקרות באותו חלון נכשלת/מתעכבת. הפתרון: writes קריטיים (בעיקר עדכוני ELO בסיום משחק) לא נכתבים ישירות ל-DB מתוך ה-tick loop של החדר — הם נרשמים תחילה כ-outbox entry (תור/רשומה מקומית, כתיבה יחידה, idempotent), ו-worker נפרד מנסה שוב לכתוב אותם ל-Postgres. אם הכתיבה נכשלת בגלל חלון ה-promotion, ה-worker פשוט מנסה שוב כשה-Master החדש זמין — בלי לאבד את העדכון ובלי לחסום את tick loop של המשחק על round-trip ל-DB.

### 6.5 כשל Redis (שכבת ה-Registry/Directory)

Redis משמש אצלנו לארבעה תפקידים קריטיים (Pub/Sub relay, מיפויי ניתוב, heartbeat/TTL, תור מאצ'מייקינג) — כל החלטת ניתוב במערכת (סעיפים 2, 6.1, 6.2) תלויה בו, ולכן הוא לא יכול להיות single point of failure בעצמו. הפתרון עקבי עם הגישה ל-Postgres: להריץ את Redis כפריסה קטנה עם replication/clustering ו-failover אוטומטי (למשל Redis Sentinel או Redis Cluster) במקום instance בודד — אותה צורת פתרון כמו ב-6.4, לא מנגנון חדש.

---

## 6.6 Observability — מצב קיים ותוכנית

**מצב קיים** (על בסיס מיפוי מפורט של הקוד):

- **Logs:** `Logger` thread-safe (`std::mutex`, 3 רמות: `Info`/`Warn`/`Error`, session separator, append-only, mirror ל-console), משמש הן server והן client, עם `tee()` ל-bus subscribers (`MoveLogSubscriber`, `SoundSubscriber`). **חסר:** לוג לסיום משחק רגיל (לכידת מלך — נרשם רק עדכון ELO, בלי `"Match N ended"`), auth failures (`bad_password` מוחזר ללקוח אך לא נרשם בשרת), room create/join errors בצד שרת, לוג ל-`disconnect_timeout`/`tearDownMatch`/`eraseRoom`.
- **Metrics:** אין מערכת exposure (לא Prometheus, לא counters/histograms מפורסמים). state פנימי שמתאים ל-gauges **כבר קיים בקוד** — `ConnectionRegistry::size()`/`seatedCount()`, `MatchQueue::size()`/`bucketCount()`/`bucketSize()`, `RoomManager::nextMatchId_` — אך `seatedCount()` ו-`MatchQueue` metrics נגישים כרגע **רק מטסטים**, לא מ-production code path.
- **Health:** אין HTTP endpoint (`/health`, `/readyz`), אין heartbeat מפורש בין client ל-server. אותות "חיים" עקיפים בלבד: WebSocket handshake + `auth_required`, tick loop פנימי (50ms, לא נגיש מבחוץ), port listen.

**תוכנית מדורגת** (מתוך מיפוי הפערים, לפני מעבר ל-heartbeat/TTL המבוזר של סעיף 6.1-6.2):

1. **סגירת פערי לוג קיימים** — סיום משחק רגיל, auth failures, room create/join errors בצד שרת. עלות נמוכה, תועלת מיידית, לא תלוי ברכיב תשתית חדש.
2. **חשיפת ה-metrics הקיימים** כ-accessors נגישים מ-production code (לא רק מטסטים) — `ConnectionRegistry::seatedCount()`, `MatchQueue` gauges.
3. **HTTP `/health` בסיסי** — readiness/liveness מינימלי, לא תלוי ב-Redis עדיין.
4. **Heartbeat/TTL** — ממוזג עם סעיף 6.1-6.2; זו אותה תשתית בדיוק (מפתחות Redis עם TTL, מרוענן מה-container החי), לא רכיב Observability נפרד מבחינת המימוש.

זהו תנאי מקדים ישיר לדרישת ה-Observability בדיאגרמת KamaTech (logs, metrics, alerts, load tests) — כרגע קיימת רק שכבת ה-logs, וגם היא עם פערים נקודתיים.

---

## 7. פירוק למיקרוסרביסים — לא רק הכפלה אופקית של אותו קוד

עד כה תואר איך ה-**game engine עצמו** (Edge/Authoritative) מתפזר בין containers — זו הכפלה אופקית של **אותו שירות**. שאלה נפרדת: האם Auth, Matchmaking, המשחק בזמן אמת, וההיסטוריה צריכים להיות שירותים נפרדים לגמרי (deployables נפרדים, סקיילינג נפרד, מחזור שחרור נפרד) — לא רק קוד משותף שמוכפל.

**למה לפצל (לא "כי אפשר", אלא סיבות קונקרטיות):**

1. **פרופילי עומס לא מתואמים** — Auth נגזר ממספר ההתחברויות, Matchmaking מעומק התור, המשחק בזמן אמת ממספר החדרים הפעילים. אם הכל חי באותו binary, נאלצים לסקל את כולם ביחד גם כשהעומסים בכלל לא מתואמים.

2. **בידוד רדיוס נזק — קשר ישיר לסעיף 6.3.** קריסת Auth (שטח פנים גדול לבאגים — `bcrypt`, פרסינג קלט, אימות) בתוך אותו process שמריץ משחקים חיים תפיל גם אותם, בלי קשר עניני. תהליך Auth נפרד הופך את זה מ"מגבלת שפה" ל**החלטת ארכיטקטורה שפותרת את הבעיה בפועל** — קריסה שם לא נוגעת בזיכרון של תהליך המשחק כלל.

3. **פריסה עצמאית** — שיפור אלגוריתם מאצ'מייקינג נפרס בלי לגעת בבינארי של מנוע המשחק, שמריץ כרגע משחקים חיים (פריסה מחדש שלו היא הפעולה הכי מסוכנת במערכת).

**חלוקה מוצעת:**

| שירות | אחראי על | תקשורת |
|---|---|---|
| **Auth Service** | login/register, `bcrypt`, מול PostgreSQL | REST/gRPC, stateless, קל לסקל |
| **Matchmaking Service** | תור ה-ELO הגלובלי (Redis Sorted Set, סעיף "רכיבי המערכת"), שיוך שחקנים ל-Authoritative container פנוי (כולל Game Allocator, ראו סעיף 2). **חשוב:** הפיצול לשירות נפרד פותר בידוד תהליכים בלבד — לא את בעיית ה-state המשותף. גם אם `MatchCoordinator` יושב בשירות נפרד, הוא עדיין חייב לקרוא/לכתוב ל-Redis כמקור אמת יחיד, כדי לתמוך בכמה replicas של השירות עצמו בלי לפצל את התור בטעות בין עותקים | קורא/כותב ל-Redis בלבד, לא נוגע בלוגיקת משחק |
| **Game Service (Edge + Authoritative)** | הליבה בזמן אמת — tick loop, `RuleEngine`, `RoomManager` | Pub/Sub (סעיף 2) |
| **History / Analytics** | כתיבת `move-log`, עדכון ELO אחרי סיום משחק | אסינכרוני לגמרי, מחוץ לנתיב הקריטי — אפשר להתחיל עם כתיבה אסינכרונית פשוטה בלי שירות נפרד, ולפצל רק כשיש עומס שמצדיק |

**מה בכוונה לא מפצלים:** `RuleEngine` נשאר תלות משותפת בתוך ה-Game Service, לא שירות עצמאי — הוא נקרא בכל tick (50ms), וקריאת רשת לכל בדיקת מהלך תהרוג latency. פיצול-יתר (כל class כמיקרוסרביס נפרד) הוא טעות בדיוק כמו אי-פיצול בכלל — שתיהן עלות אמיתית, בכיוונים הפוכים.

---

## סיכום — סדר עדיפויות מעשי

1. PostgreSQL Master יחיד (מחליף SQLite) — שינוי הכי פשוט עם התועלת המיידית ביותר.
2. Redis לרישום `userId -> edge_container` ו-`roomId -> authoritative_container`, כולל הפרדה לוגית Matchmaking/Allocation ואימות גישה לחדר דרך session ticket (סעיף 2).
3. הפרדת Edge (מחזיק חיבורים) מ-Authoritative (מחזיק state), עם Pub/Sub ביניהם (סעיף 2) — כולל החלטת MVP הנעולה על אובדן פקודת מהלך ב-fire-and-forget (סעיף 2, פסקת Step 3 MVP). **מצב קוד נוכחי (Step 3 MVP):** בינארי אחד עם `SERVER_ROLE=monolith|edge|auth` (ברירת מחדל `monolith` ל-CI/`server-test`). `edge`/`auth` מחוברים ב-Redis Pub/Sub: seated (`room:{id}` / `room:{id}:updates`) + control (`auth:{id}:inbox` / `edge:{id}:inbox`). Edge דורש `AUTH_CONTAINER_ID`. יעד MVP: Authoritative אחד + N Edges (sharding לכמה Authoritative נדחה). Smoke ידני: `.\scripts\smoke-edge-auth.ps1`. **Step 4:** `Dockerfile` + `docker-compose.yml` מריצים postgres+redis+auth+edge מקומית (בלי שירות monolith ב-Compose; CI נשאר native).
4. K8s/K3s עם autoscaling policy (כלל ה-70%).
5. Thread pool על io_context משותף + strand per room (סעיף 5) — ניצול מלא של הליבות בכל container, בלי mutex בלוגיקת המשחק.
6. Observability — סגירת פערי לוג קיימים, חשיפת metrics, health endpoint בסיסי (סעיף 6.6), ולאחר מכן heartbeat + TTL (כולל fencing tokens נגד split-brain) על מיפויי Redis (userId->edge, room owner) — self-healing בלי cleanup יזום, ומדיניות Void Match לקריסת authoritative (סעיף 6.1-6.3).
7. תוכנית כשל ל-PostgreSQL (replica vs. master promotion, outbox לכתיבות ELO) ול-Redis עצמו (replication/clustering) — סעיף 6.4-6.5.
8. פירוק לשירותים נפרדים (Auth / Matchmaking / Game / History) — לא הכרחי מהיום הראשון, אבל מומלץ לפני שסקיילינג הופך לצורך דחוף (סעיף 7).
9. רק בהמשך: Read Replicas, Sharding, פרוטוקול בינארי.