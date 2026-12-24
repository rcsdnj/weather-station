// What this site shows. Each nginx site serves its own copy of this file at
// /config.js (see conf/rgs-station-site); this default is the rcsdnj station.
//
//   title, heading: tab title and page heading; omit to use the texts in i18n.js
//   groups:  true splits the cards into Exterior and Interior panels
//   metrics: which readings to show. Derived readings (feels-like, dew point,
//            difference from outside) appear only when their inputs are shown.
const SITE = {
  groups: true,
  metrics: ["wind", "temperature", "humidity", "pressure", "indoor_temperature", "indoor_humidity"]
};
