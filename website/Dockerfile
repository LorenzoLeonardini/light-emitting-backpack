FROM node:26

WORKDIR /app
COPY package* .

RUN npm i

COPY . .
RUN npm run build

CMD ["node", "build"]
