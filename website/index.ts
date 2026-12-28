import express from "express";

const app = express();

let expiration = 60;
let last_seen = 0;
let tot_calls = 0;

app.get("/", (req, res) => {
  const online = new Date().getTime() <= last_seen + expiration;
  res.send(
    `Backpack is ${online ? "online" : "offline"}<br />Calls received: ${tot_calls}`,
  );
});

app.post(`/${process.env.SECRET || "secret"}`, express.json(), (req, res) => {
  const { exp, calls } = req.body;
  last_seen = new Date().getTime();
  expiration = exp * 1000;
  tot_calls = calls;

  res.send("thx");
});

app.listen(3000, () => {
  console.log("Listening on port 3000");
});
