// US band-half labels in kHz; the 60 m labels are channel centers.
const bands = [
    { name: '160m', low: 1800, high: 2000, labels: [1825, 1975] },
    { name: '80m', low: 3500, high: 4000, labels: [3625, 3875] },
    { name: '60m', low: 5330, high: 5407, labels: [5332, 5405] },
    { name: '40m', low: 7000, high: 7300, labels: [7075, 7225] },
    { name: '30m', low: 10100, high: 10150, labels: [10110, 10140] },
    { name: '20m', low: 14000, high: 14350, labels: [14100, 14275] },
    { name: '17m', low: 18068, high: 18168, labels: [18090, 18150] },
    { name: '15m', low: 21000, high: 21450, labels: [21100, 21375] },
    { name: '12m', low: 24890, high: 24990, labels: [24910, 24970] },
    { name: '10m', low: 28000, high: 29700, labels: [28425, 29275] },
];

module.exports = { bands };
