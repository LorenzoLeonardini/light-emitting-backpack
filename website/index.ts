import express from "express";

const app = express();
app.set("view engine", "ejs");
app.use(express.static("./static"));

let expiration = 60;
let last_seen = 0;
let tot_calls = 0;

app.get("/", (req, res) => {
  const online = new Date().getTime() <= last_seen + expiration;
  res.render("index", {
    online,
    calls: tot_calls,
  });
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
